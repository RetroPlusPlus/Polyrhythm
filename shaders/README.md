# Engine shaders

The engine's GPU shaders. Authored once in HLSL; **compiled by every build, on every
platform, to that platform's native format** as an ordinary build step. No bytecode is
committed and nothing is cross-built — a developer cloning the repo builds their own
shaders with their platform's standard tools.

## Layout

```
shaders/
├── src/                       ← HLSL source (the human-authored truth)
│   ├── blit.vert.hlsl         ← fullscreen-triangle blit (viewport → swapchain)
│   ├── blit.frag.hlsl         ← samples the viewport texture
│   ├── blit_fractional.frag.hlsl ← the fractional fill's area-exact filter
│   ├── tile.vert.hlsl         ← fullscreen triangle over the viewport (tile and raster layers)
│   ├── tile.frag.hlsl         ← tilemap index → atlas sample (the compositor's tile path)
│   ├── raster.frag.hlsl       ← a raster layer's pixels (a hosted machine's picture, or the program's own)
│   ├── sprite.vert.hlsl       ← instanced per-sprite quad from a sprite storage buffer
│   ├── sprite.frag.hlsl       ← indexed atlas → transparency discard → palette → inline effects (the sprite path)
│   ├── sprite_below.frag.hlsl ← a Below-scope sprite: grades or distorts the scene through its silhouette
│   ├── sprite_emission.frag.hlsl ← a sprite's Bloom / Glow light into its field on the emission atlas
│   ├── sprite_history.vert.hlsl  ← the sprite quad drawn into its rect of the sprite-history store
│   ├── sprite_history.frag.hlsl  ← a `// @retropp:history` stage's retained value for a sprite
│   ├── postprocess.vert.hlsl  ← shared fullscreen-triangle vertex for every post-process stage
│   ├── displace.frag.hlsl     ← RowDisplacement built-in effect (wavy water / heat haze)
│   ├── ripple.frag.hlsl       ← Ripple built-in effect (a water droplet)
│   ├── swirl.frag.hlsl        ← Swirl built-in effect (a whirlpool)
│   ├── colorfill.frag.hlsl    ← ColorFill built-in effect
│   ├── colorfill_gather.frag.hlsl ← many ColorFill regions in one fullscreen pass
│   ├── gleam.frag.hlsl        ← Gleam built-in effect (a luminance-keyed sheen sweep)
│   ├── saturation.frag.hlsl   ← ColorSaturation built-in effect
│   ├── emission_extract.frag.hlsl ← Bloom / Glow, stage 1: a frame's or layer's emission
│   ├── emission_extract_rect.vert.hlsl ← a Below-scope field's rect on the emission atlas
│   ├── emission_extract_rect.frag.hlsl ← the scene's emission over that rect
│   ├── emission_blur.frag.hlsl    ← Bloom / Glow, stage 2: one axis of the separable blur
│   ├── emission_composite.frag.hlsl ← Bloom / Glow, stage 3: the halo added over the source
│   ├── halo_composite.vert.hlsl   ← one quad per sprite-halo field
│   ├── halo_composite.frag.hlsl   ← a sprite layer's whole-silhouette halos added over its content
│   ├── region_batch.vert.hlsl ← instanced quads: many additive regions of one stage in one pass
│   ├── region_select.frag.hlsl← region gate: confine any effect to a shape (inside ? eff : src)
│   ├── region_select_curve.frag.hlsl      ← the gate for a curve boundary, analytic
│   ├── region_select_curve_mask.frag.hlsl ← the gate for a curve boundary, by a baked distance mask
│   ├── region_stencil.frag.hlsl           ← Transparency: the source made see-through in or around a shape
│   ├── region_stencil_curve.frag.hlsl     ← the same for a curve boundary, analytic
│   ├── region_stencil_curve_mask.frag.hlsl← the same for a curve boundary, by a baked distance mask
│   └── blend.frag.hlsl        ← a container's isolated render composited under its BlendMode
├── include/                   ← game-shader preambles the generator adds; never on the -I path
│   ├── retropp_effect.hlsli   ← frame/layer/region stage (source texture + sampler), prepended
│   ├── retropp_sprite_effect.hlsli       ← sprite stage, injected into sprite.frag / sprite_history.frag
│   ├── retropp_sprite_below_effect.hlsli ← lens stage, injected into sprite_below.frag / sprite_history.frag
│   └── retropp_emission_rect_effect.hlsli← a lens's emission() body, injected into emission_extract_rect.frag
├── common/                    ← the engine's own shared kernels, reached by #include from src/
│   ├── blend_ops.hlsli        ← blendOp: the separable BlendMode operator
│   ├── curve_sdf.hlsli        ← quadratic-Bezier boundary distance (reads uSegs)
│   ├── polygon_sdf.hlsli      ← polygon boundary distance (reads uPoints)
│   ├── emission_mask.hlsli    ← glowMask: the emission keying function
│   ├── emission_field.hlsli   ← sampleEmissionField (reads uEmissionRects)
│   ├── rounding.hlsli         ← roundHalfUp: the CPU mirror's tie rule
│   ├── sprite_color.hlsli     ← applyGleam, applySaturation
│   ├── sprite_blend.hlsli     ← blendChannel, applyBlendMode
│   ├── sprite_stencil.hlsli   ← stencil coverage + the inline-polygon distance
│   ├── sprite_displace.hlsli  ← art-space RowDisplacement / Ripple / Swirl re-reads
│   └── sprite_art_sample.hlsli← the sprite context + retroppSpriteArtSample
├── gen_shader.cmake           ← build-time generator: HLSL → this platform's bytecode → header
├── gen_effect_fields.cmake    ← reflects each custom shader's cbuffer → ScreenSpaceEffect params + packers
└── README.md                  ← this file
```

The generator is wrapped by a CMake function `retropp_generate_shader(STEM … SRC … OUT … [HEADERS_VAR …] [PREAMBLE …] [<variant keyword>…])` (root `CMakeLists.txt`), which the engine calls for its own stems above with `STEM`, `SRC`, `OUT` and `HEADERS_VAR` alone. Each generated header exposes one ready-to-use `retropp::shaders::<stem>` `ShaderVariants` constant (the renderer binds it directly). `PREAMBLE` and the variant keywords (`BATCHED`, `GATHER`, `SPRITE`, `SPRITE_BELOW`, `EMISSION`, `EMISSION_EXTRACT`, `EMISSION_RECT`, `HISTORY_RECT`, `HISTORY_RECT_BELOW`, and the marks `EMISSION_CONSUMER`, `HISTORY`, `HISTORY_BODY`, `HISTORY_CONSUMER`, `ADDITIVE` that ride with them) are what `retropp_autocompile_shaders` passes to compile a game's custom stage into each variant its declarations call for; each variant is a constant of its own, `<stem>_<variant>`.

A consuming game does **not** call the generator directly. It registers a **custom shader stage by path** —
`renderer.registerPostProcessStage("game/shaders/foo.frag.hlsl")` — and the CMake function
`retropp_autocompile_shaders(<target>)` (applied once per consumer target) scans the target's sources for
those `.hlsl` paths, compiles each through the generator, and registers it under the path. The game's
shader declares its **own** parameter cbuffer; a second generator (`gen_effect_fields.cmake`) reflects it
and surfaces those fields on `ScreenSpaceEffect` by name (plus a packer that fills the cbuffer), so the
game sets its shader's params **inline** — no uniform struct. See
[`docs/guide/rendering.md`](../docs/guide/rendering.md) "Custom shader stages"; the engine's
`custom_shader_demo` registers three custom shaders this way.

Generated headers land in the **build tree**, never in the repo: the engine's in `<build>/generated-shaders/shaders/generated/`, a consumer target's custom stages in `<build>/autoshaders/<target>/shaders/generated/`. Both are included by the `shaders/generated/<stem>.h` path.

### Two directories of `.hlsli`

`include/` and `common/` hold shared shader text and work in opposite directions:

- **`include/`** — preambles the generator places in a game's custom fragment, which is what hands that shader `sampleSource()` and the engine cbuffer: `retropp_effect.hlsli` is prepended to the frame / layer / region variants, and the sprite-path preambles are injected with the game's body at a hook in the engine fragment the variant is built on. A game never `#include`s them; they are already in its translation unit.
- **`common/`** — the engine's own shared kernels, reached by a real `#include` from `src/`. Only this
  directory is on the `-I` path of the HLSL frontends (`glslang`, `dxc`).

Keeping `include/` off the search path is what stops a game shader from `#include`-ing a declaration it has
already been handed, which would be a redefinition.

Every header in `common/` is a build dependency of every generated shader, so editing one recompiles them
all. A header that reads shader-declared state — a cbuffer or a texture — names that requirement at its top
and is included **after** the shader's declarations rather than at the top of the file.

## Per-platform generation

CMake compiles each shader to the one format this platform's `SDL_GPU` backend runs,
at build time, with the platform's native tools:

| Platform | Format | Backend | Tools (build-time only) |
|---|---|---|---|
| macOS | metallib | Metal | `glslang` + `spirv-cross` + Metal toolchain — `brew install glslang spirv-cross`; metallib via `xcrun metal`/`metallib` |
| Linux | SPIR-V | Vulkan | `glslang` — `apt install glslang-tools` |
| Windows | DXIL | Direct3D 12 | `dxc` — ships with the Windows SDK |

The generator is a pure CMake script (`cmake -P`) — no Python or other scripting
runtime; CMake is the one tool every build already requires. A missing shader tool
fails the CMake configure with the install hint. The tools are build-time dependencies
only — the shipped binary embeds the bytecode and needs nothing.

Each generated header exposes the same symbol on every platform: `retropp::shaders::<stem>`, a `constexpr ShaderVariants` with a slot per format — SPIR-V, DXIL, metallib — each a bytecode span and its entrypoint name. This platform's slot holds the compiled bytes (a `<stem>_detail::kBytes` array); the other two are absent variants with null data, which `shader_format.h`'s `selectShader` skips, and a device never reports a format its backend doesn't run, so the renderer code is identical on every platform.

Editing a `src/*.hlsl`, a preamble, a `common/*.hlsli` or `gen_shader.cmake` regenerates the affected headers on the next build automatically — they are ordinary build dependencies.

### MSL binding fidelity

`gen_shader.cmake` passes `--msl-decoration-binding` to spirv-cross so Metal
`[[texture(n)]]` / `[[buffer(n)]]` indices come from the HLSL register numbers —
the same slot order the renderer binds resources in. Without it, spirv-cross
allocates indices in variable-ID order, which can silently swap same-set resources
(observed: `tile.frag`'s atlas and tilemap swapping slots).

## Resource bindings (SDL_GPU convention)

Authored per the `SDL_CreateGPUShader` docs so the per-platform compilers map them
correctly across backends:

- Vertex inputs use `TEXCOORD0`, `TEXCOORD1`, … semantics; system values use `SV_*`.
- A fragment shader's sampled texture + sampler live in register `space2`
  (`register(t0, space2)` / `register(s0, space2)`).
- A fragment shader's read-only **storage** textures continue the `t` register file in
  `space2` *after* the sampled textures (sampled first, then storage).
- A fragment shader's **uniform** buffers live in `space3` (`register(b0, space3)`).
- A custom stage's sampled textures are the source, then the emission field when the stage declares `// @retropp:emission`; its storage textures are the row-data store, then the retained image and its coverage when it declares `// @retropp:history`. A history stage's engine cbuffer (`RetroppEngineEffect`, `b0, space3`) carries `uHistorySpan`, the game time since the previous frame in ticks, in its seventh lane, which `historySpan()` returns; on any other stage that lane is padding. A history stage's sprite and lens variants read three storage textures after their rect table: the sprite-history store, its coverage, and the table that finds each sprite's image in it.

## The tile shaders

`tile.vert.hlsl` emits the same fullscreen triangle as the blit (it covers the offscreen viewport
target); `tile.frag.hlsl` turns each output pixel into a layer-local pixel, applies the layer scroll and
the optional per-layer transform, wraps into the tilemap per the layer's wrap mode, `Load`s + unpacks the
**two-word** cell, resolves the cell's atlas handle to its region in the flat store via the global
atlas-region table, `Load`s the palette **index** from the indexed atlas, applies transparency, and
`Load`s the final color from the palette store. The tile path is **all integer `Load` — no sampler**.
Its bindings:

| Resource | Register | Kind | Notes |
|---|---|---|---|
| flat atlas store | `t0, space2` | read-only storage texture | `R32_UINT`, integer `Load`; every uploaded sheet laid out on shelves in one store |
| tilemap cells | `t1, space2` | read-only storage texture | `R32G32_UINT`, integer `Load`; the `packTileCell` two-word layout |
| palette store | `t2, space2` | read-only storage texture | a UNORM color texture `Load`ed as `float4`; FLAT colors wrapped W wide → texel `(flat%W, flat/W)` |
| atlas-region table | `t3, space2` | read-only storage texture | `R32G32B32A32_UINT`, one texel per `AtlasId` → `(place, cols, transpMaskLo, transpMaskHi)`; `place` carries the sheet's column in its low 16 bits and its row in the high 16 |
| `TileUniforms` | `b0, space3` | uniform buffer | scroll, layer and tilemap sizes, tile px, alpha, palette-store width, compose scale, the evaluation grid's snap, the inverse transform rows, and a control word (has-transform, footprint edge, wrap mode); 112 bytes |

`num_samplers = 0`, `num_storage_textures = 4` for the tile fragment shader; they bind in one
`SDL_BindGPUFragmentStorageTextures` call.

The two-word cell the shader unpacks — word 0 `[tile:16][flipX:1][flipY:1]`, word 1
`[atlas:16][palette:16]` — mirrors `retropp::packTileCell` / `unpackTileCell` exactly (the unit-tested
reference). The atlas handle indexes the global atlas-region table; the palette handle **is** the flat
offset into the palette store, read directly with no per-layer set. There is no priority bit; depth is
layer `z` alone. The wrap math (`floorModF`) mirrors `retropp::sampleTilemap`; the shader wraps in float
with `floor()` because HLSL integer `%` is undefined for negative operands across backends.

**Transparency is two independent layers, both per-pixel in the shader.** *Structural*: the sheet's
transparent-index set is a 64-bit bitmask carried in the atlas-region texel's `.z` (indices 0–31) and `.w`
(32–63); a pixel whose palette index is a member is `discard`ed — a hole the lower layer shows through.
*Material*: a palette entry whose alpha is 0 is also `discard`ed. The empty index set (the default) and
opaque entries discard nothing, so a faithful opaque background draws every pixel. An index ≥ 64 is
expressible only via alpha. The per-pixel `ScreenSpaceEffect` compositing happens in the post-process
stages, not here.

## The sprite shaders

`sprite.vert.hlsl` is an **instanced per-sprite quad** — 6 `SV_VertexID` values trace a unit quad's two triangles, one instance (`SV_InstanceID`) per sprite. There is **no vertex buffer**: each sprite's record is read from a read-only **storage buffer**, a `ByteAddressBuffer` of 128-byte `GpuSprite` records at byte `SV_InstanceID × 128` (byte addressing, because SDL's D3D12 backend leaves a structured buffer's stride at 0, which AMD uses to index one). The record holds the quad's **clip-space homography** — the whole transform chain (scroll subtraction, the per-sprite and per-layer transforms, viewport scale, top-left-origin V-flip) is baked CPU-side in `retropp::makeGpuSprite` — so the vertex stage carries **no uniform buffer**, just the one storage buffer. It emits the real homogeneous `w`, so a tilted sprite foreshortens and its UV interpolates perspective-correct.

`sprite.frag.hlsl` finds the within-sprite **quad coordinate** — the interpolated UV, or, for a sprite on the analytic flag (transformed on the Viewport grid, or displacing its own art), the viewport cell's center mapped through the record's screen→unit inverse. A displacement pre-pass moves the read for the chain's `RowDisplacement` / `Ripple` / `Swirl` steps. The art read (`retroppSpriteArtSample`) flips and rotates the pixel per the sprite's flags, resolves the sprite's own atlas handle to its store region via the global atlas-region table, addresses the indexed atlas at the sprite's top-left cell origin + that pixel (a `w×h` sprite reads a contiguous `w×h` atlas rectangle — a 16×16 sprite spans a 2×2 cell block), `Load`s the palette **index**, applies the **same two-layer transparency as the tile path** (the sheet's transparent-index set, then a fully-transparent palette entry), and `Load`s the color from the palette store. The sprite's inline effect run follows — its chain steps in list order, then its region steps over their quad-space shapes — and the pixel is scaled by the layer alpha × the sprite's own alpha. Every art, palette and record read is an integer `Load`; the one filtered read is a region `Bloom`'s halo, sampled from the emission atlas.

| Resource | Register | Kind | Notes |
|---|---|---|---|
| sprite records | `t0, space0` | read-only storage buffer (vertex) | `ByteAddressBuffer` of 128-byte `GpuSprite` records, indexed by `SV_InstanceID` |
| emission atlas | `t0` / `s0, space2` | sampled texture + sampler (fragment) | a 2-D array of sheets holding each region `Bloom`'s field; linear, CLAMP |
| flat atlas store | `t1, space2` | read-only storage texture (fragment) | `R32_UINT`, integer `Load`; one palette index per pixel |
| palette store | `t2, space2` | read-only storage texture (fragment) | a UNORM color texture `Load`ed as `float4`; FLAT colors wrapped W wide → texel `(flat%W, flat/W)` |
| atlas-region table | `t3, space2` | read-only storage texture (fragment) | `R32G32B32A32_UINT`, one texel per `AtlasId` → `(place, cols, transpMaskLo, transpMaskHi)`; `place` carries the sheet's column in its low 16 bits and its row in the high 16 |
| sprite-effect records | `t4, space2` | read-only storage texture (fragment) | `R32G32B32A32_FLOAT`, ten texels per record, one record per row (`retropp::SpriteFxRecord`); a sprite's slice is `fxOffset`/`fxCount` in its `GpuSprite` |
| emission rect table | `t5, space2` | read-only storage texture (fragment) | `R32G32B32A32_FLOAT`, two texels per field (`retropp::EmissionRectEntry`) |
| `SpriteFragUniforms` | `b0, space3` | uniform buffer (fragment) | tile px, layer alpha, palette-store width, compose scale, the evaluation grid, and in a history stage's sprite, lens and history-fill variants `uHistorySpan`, the game time since the previous frame in ticks; 32 bytes |

Vertex stage: `num_storage_buffers = 1`, `num_uniform_buffers = 0`. Fragment stage: `num_samplers = 1`, `num_storage_textures = 5`, `num_uniform_buffers = 1`. A layer that authors no region `Bloom` binds a 1×1 stand-in atlas and a one-row table, so every sprite pipeline has one layout. A sprite names its own sheet and palette directly in its record — `atlasPalette` packs the atlas handle (low 16 bits, indexing the atlas-region table) and the palette flat offset (high 16 bits) — so one sprite layer mixes sheets and palettes with no per-layer set. The record mirrors `retropp::GpuSprite` / `makeGpuSprite` / `packSpriteFlags` exactly (the unit-tested reference). `flags` carries `flipX` (bit 0), `flipY` (bit 1), the rotation (bits 2–3), the analytic flag (bit 4) and the has-displacement flag (bit 5); a copy of the record drawn by `sprite_emission.frag` or `sprite_history.frag` names the effect step it draws for in bits 8–15. There is no priority bit; depth is layer `z`, then `Sprite::z` within the layer.

The sprite path's other fragments share `sprite.vert.hlsl`'s records and bindings scheme:

- **`sprite_below.frag.hlsl`** draws a sprite whose effects are `Below` scope — a lens. It reads the scene beneath the layer at `t0`/`s0` and the emission atlas at `t1`/`s1`, so the five storage textures move to `t2`…`t6`; the art's alpha is the lens's coverage, and the effect run grades or distorts the scene.
- **`sprite_emission.frag.hlsl`** draws a glowing sprite's light into its field on the emission atlas: no sampler, the first four storage textures at `t0`…`t3`, additive blend.
- **`sprite_history.vert.hlsl` / `sprite_history.frag.hlsl`** write a `// @retropp:history` stage's retained value for a sprite into the sprite-history store, at viewport resolution: the vertex stage passes the rect's offset from the record's last two words, and the fragment takes `sprite.frag`'s bindings at Layer scope or `sprite_below.frag`'s at Below scope, plus the three history textures, writing the value and a coverage of 1.

A game's custom stage reaches the sprite path through generated variants of these fragments (its body injected at a hook, with `retropp_sprite_effect.hlsli` or `retropp_sprite_below_effect.hlsli`), at the same bindings; a `// @retropp:history` stage's variants add the sprite-history store, its coverage and its rect table as three storage textures after the emission rect table.

> **Why the vertex stage has no uniform buffer.** SDL_GPU's Metal backend places a stage's storage buffers at `[[buffer]]` indices *offset past* its uniform buffers (`SDL_gpu_metal.m`), but the single-pass HLSL→SPIR-V→MSL generator (`--msl-decoration-binding`) maps both a `t0`-space0 storage buffer and a `b0`-space1 uniform buffer to `[[buffer(0)]]` — Metal rejects the duplicate slot and shader creation fails. A vertex stage with both a storage buffer and a uniform buffer can't be expressed for Metal and Vulkan simultaneously through this toolchain. Baking the screen→clip transform into each sprite record leaves the vertex stage with a single buffer, sidestepping the collision. A genuinely multi-buffer stage would need a richer MSL remap (or `SDL_shadercross`) than this generator provides.

The tile, raster and sprite pipelines share the offscreen viewport target and the same alpha blend, so tile, raster and sprite layers interleave by `z` — a run of Normal layers with no effects draws in one render pass, each layer through its own pipeline.
