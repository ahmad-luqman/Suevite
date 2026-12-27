# Custom shaders

A surface shader is a project's own GLSL for how a material looks: a `.bshader` file under `Assets/` whose code runs for
every pixel of the material and changes the surface the engine then lights. Shadows, clustered lights, ambient light,
blending, fog, TAA and picking keep working, because the engine compiles the code into each of its own mesh passes.

A shader and a material that uses it:

```glsl
// Assets/Shaders/Dissolve.bshader
#pragma param color EdgeColor 1 0.4 0.1 1
#pragma param float Amount 0.3
#pragma param texture Noise gray

void SurfaceMain(SurfaceInput fragment, inout Surface surface)
{
	float height = texture(Noise, fragment.UV).r;
	surface.Alpha = height < params.Amount ? 0.0 : 1.0;
	surface.Emissive += params.EdgeColor.rgb * 5.0 * smoothstep(0.05, 0.0, height - params.Amount);
}
```

```json
{
	"Version": 1,
	"AlbedoMap": "Assets/Textures/Rock.png",
	"AlphaMode": "Mask", "DoubleSided": true,
	"Shader": "Assets/Shaders/Dissolve.bshader",
	"Parameters": { "Amount": 0.5, "Noise": "Assets/Textures/Noise.png" }
}
```

In the editor: **New Surface Shader...** in the Content Browser's context menu writes a file to start from; drop it onto
the **Shader** field of a material in the Material Editor, which then shows a widget for each parameter. A saved shader
file is compiled again and shown at once (the file watcher, or `asset.refresh` for agents).

## The code

A `.bshader` defines `void SurfaceMain(SurfaceInput fragment, inout Surface surface)` and whatever functions it needs. It is
GLSL 4.50 with everything up to the usual built-ins (`texture`, `dFdx`, `mix`...).

`fragment`, what is being drawn:

| Field | Meaning |
|-------|---------|
| `vec3 WorldPosition` | in meters |
| `vec3 WorldNormal` | unit, interpolated from the mesh, turned towards the side being drawn; no normal map |
| `vec4 WorldTangent` | `xyz` along +U, `w` the handedness |
| `vec2 UV`, `vec2 UV1` | the mesh's texture coordinates, without the material's UV transforms |
| `vec3 ViewDirection` | unit, from the surface to the camera |
| `vec2 ScreenUV` | place in the picture, (0, 0) top left; (0, 0) everywhere in the shadow pass |
| `bool FrontFacing` | whether the front of the triangle is seen |
| `float Time` | seconds of play, stopped by a pause; 0 while editing |

`surface` starts as what the material's own values and maps say, so an empty `SurfaceMain` changes nothing:

| Field | Meaning |
|-------|---------|
| `vec3 Albedo` | linear color |
| `float Alpha` | coverage: compared with `AlphaCutoff` (Mask) or blended (Blend); ignored by Opaque materials |
| `vec3 Normal` | world space; need not be unit length |
| `float Metallic`, `float Roughness`, `float Occlusion` | 0 to 1 |
| `vec3 Emissive` | linear, may exceed 1 |
| `float Clearcoat`, `float ClearcoatRoughness`, `vec3 ClearcoatNormal` | the coat over it |
| `float Transmission` | what passes through; only for materials drawn blended |

Values out of range are clamped afterwards. The material decides how it is drawn, not the code: `AlphaMode`, `DoubleSided`
and whether it blends come from the `.bmaterial`. Discarding pixels is what `Alpha` with `AlphaMode` `Mask` does, in every
pass alike, so `discard` itself is not allowed.

Helpers: `ApplyNormalMap(fragment, texture(MyNormals, fragment.UV).xyz, 1.0)` gives the world-space normal of a normal map's
sample (glTF convention, the last argument scales its bumps), and `FresnelSchlick(cosTheta, F0)` and `EvaluateLight(N, V, L,
radiance, albedo, metallic, roughness, F0)` are the engine's own reflection functions. Other names of the engine's shaders
are visible too, but they are not part of the interface and change without notice.

## Parameters

Each `#pragma param <type> <Name> [default]` declares a value that materials set. Names begin with a capital letter.

| Type | In code | In a material | Default |
|------|---------|---------------|---------|
| `float`, `int` | `params.Name` | a number | 0 |
| `bool` | `params.Name` | `true`, `false` | `false` |
| `vec2`, `vec3`, `vec4` | `params.Name` | an array of numbers | zeros |
| `color` | `params.Name` (a `vec4`, linear) | an array of 4 numbers | zeros |
| `texture` | `texture(Name, uv)` | a texture reference | `white` (or `black`, `gray`, `normal`) |
| `color_texture` | `texture(Name, uv)` | a texture reference | the same |

`color_texture` is for pictures (albedo, emission), stored in sRGB; `texture` is for data (noise, masks, normals).
Textures repeat and are filtered like the material's own. A shader has at most 16 values and 8 textures.

An entity can have its own values without a material of its own. They are the `Material` component's `Parameters`, always four
numbers of which the first ones count (1 for `true`):

```lua
self.entity:SetComponent("Material", { Parameters = { { Name = "Amount", Value = { 0.8, 0, 0, 0 } } } })
```

`SetComponent` replaces the whole list. A `PropertyAnimation` track animates one as `Parameters[Amount].Value`. Textures are the
material's alone. Entities that differ only in these values still draw as one batch.

## Lighting

`#pragma lighting <model>` picks what happens to the surface:

- `lit` (the default): the engine's lighting.
- `unlit`: `Albedo + Emissive` as they are, behind the scene's fog, for holograms, screens and flat styles.
- `custom`: the shader's own function runs for each light that reaches the pixel, and the results add up:

```glsl
#pragma lighting custom
#pragma param float Bands 3

void SurfaceMain(SurfaceInput fragment, inout Surface surface) {}

vec3 LightMain(SurfaceInput fragment, Surface surface, LightInput light)
{
	float lit = ceil(max(dot(surface.Normal, light.Direction), 0.0) * params.Bands) / params.Bands;
	return surface.Albedo * light.Radiance * lit;
}
```

`light.Direction` is the unit vector to the light and `light.Radiance` its color and intensity after distance, cone and
shadows. Ambient light from the sky and `Emissive` are added as for `lit`; set `surface.Occlusion = 0.0` to leave the ambient
part out.

## Sharing code

`#include "Noise.glsl"` pastes a `.glsl` file, named relative to the file that includes it, from anywhere under `Assets/`. A
file is pasted at each `#include`, so one that several files need wants an include guard. `#pragma param` and `#pragma
lighting` belong in the `.bshader` itself.

## Errors

A shader that does not compile is reported with the file and line, also inside an included file:

```
Assets/Shaders/Dissolve.bshader:7: 'hieght' : undeclared identifier
```

- `project.validate` compiles every `.bshader` and reports a material's parameters its shader does not take. Values on
  components that no shader declares are warnings.
- `asset.write` refuses a `.bshader` that does not compile and leaves the old file (write included files first).
- `shader.info` compiles a file and lists its parameters, textures, lighting and includes.
- In the game and the editor, the log has the error and the material is drawn in glowing magenta. While a shader is still being
  compiled in the background, the material is drawn without it; `asset.preload` with `wait` avoids that.

Not allowed in surface code: `discard`, `gl_FragDepth`, `layout`, `uniform`, `buffer`, a `main` function, `#version`,
`#extension` and `#line`. A shader with everything it includes may be 1 MiB.

Shaders are trusted code, like scripts: an endless loop hangs the GPU, and nothing stops it.

## How it works

Shaders ship as source, in exports too, and the runtime compiles them with glslang on the asset loading threads: about 60 ms each
in a Debug build. `Asset/SurfaceShader` reads the declarations and compiles the code once per mesh pass (lighting, the four
depth/normal prepass variants, picking and alpha-tested shadows) by including it into the engine's own shader sources, which
are embedded as text next to their SPIR-V. `Include/Surface.glsl` is the wrapper between them.

- **Data.** A material with a shader has two records in the material buffer: its own, then one whose sixteen `vec4` hold the
  parameters in the order of their declaration. That keeps the storage buffers of a stage at four and lets draws that differ
  only in parameters batch.
- **Textures.** Set 1 gets a second layout with the shader's textures in slots 10 to 17 after the material's own; unused ones
  hold a one-pixel default. The lighting pass then reads 28 textures, more than the 16 that Vulkan guarantees per stage; every
  desktop driver allows far more, and the log warns where one does not.
- **Pipelines** are made when a shader is first drawn and kept while it is in use.
- **Occlusion culling** treats these materials like any other: only opaque ones hide things, and surface code cannot
  punch holes into an opaque material.
- **Opaque shadows** do not run surface code; Mask materials cast the shadow their `Alpha` leaves. The view direction is towards
  the camera there too, so holes that follow the view look the same in the shadow.

Not available yet: moving vertices, reading the picture or the depth behind the surface, and shaders for particles, UI or
the whole screen ([ROADMAP](../ROADMAP.md)).
