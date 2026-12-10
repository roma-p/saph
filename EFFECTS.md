# MillSaph effects

The 32 effects of the plugin (`src/effects/list.def`, their code in `src/effects/`), shown in
the hosts as `MS_<Name>` in the MillSaph category. Overlay: controls drawn in the viewer;
Presets: a Load Preset button (`presets/<effect>/`).

## Blur and sharpen

| Effect | What it does | Overlay | Presets |
|---|---|:---:|:---:|
| MS_BandPass | Band-pass filter: the difference of two blurs, scaled and offset by a gray value. | yes | yes |
| MS_EdgeAwareBlur | Blurs regions of similar color while preserving edges between regions of different colors. | yes | yes |
| MS_EdgeBlur | Blurs the image along its edges. | yes | yes |
| MS_RackDefocus | Blurs the image as an out-of-focus lens would, by its shape. | yes | yes |
| MS_SoftFocus | Soft focus: the Source with a soft glow from its own blur, darks kept. | yes |  |

## Distort and warp

| Effect | What it does | Overlay | Presets |
|---|---|:---:|:---:|
| MS_Distort | Warps the Source by the slopes of the Lens input, like looking through textured glass. |  | yes |
| MS_DistortBlur | Blurs the Source along the slopes of the Lens input, like streaked glass. |  |  |
| MS_WarpPolar | Polar warp: the Source wrapped round a centre, its width round the circle and its height from an inner to an outer radius. | yes |  |
| MS_WarpFishEye | Fish-eye lens: the Source bulged (or pinched) round a centre. | yes |  |
| MS_WarpPuff | Puff: the Source puffed away from (or shrivelled towards) its own bright parts. |  |  |
| MS_WarpWaves2 | Two waves rippling the Source, each its own direction, size and speed. |  |  |
| MS_WarpDrops | Ripples spreading from the bright spots of the Centers input, as drops on water. | yes |  |
| MS_Shake | Shakes the Source over time like a handheld or bumped camera: random and wave motions, zoom and tilt, each colour channel its own, with motion blur. |  |  |

## Light

| Effect | What it does | Overlay | Presets |
|---|---|:---:|:---:|
| MS_Glow | Glows from the parts of the image brighter than a threshold. | yes | yes |
| MS_Glint | Star-shaped rays from the parts of the image brighter than a threshold. | yes | yes |
| MS_Glare | A glare (glows, rays, sectors, rings) on each bright spot of the image. | yes | yes |
| MS_LensFlare | A lens flare: glows, rays, rings and ghosts along the line from the pivot through the hotspot. | yes | yes |

## Stylize

| Effect | What it does | Overlay | Presets |
|---|---|:---:|:---:|
| MS_Mosaic | Turns the image into a grid of flat cells, each the colour of the image at its centre. |  | yes |
| MS_JpegDamage | Damages the image as a low-quality JPEG file does: blocks, lost detail, blurred colours. |  | yes |
| MS_PixelSort | Sorts the pixels by brightness (or hue, a channel...) along lines, rays or rings, in the runs a threshold leaves. |  | yes |
| MS_TVDamage | A damaged TV picture: static, interference, ghosts, rolling and sliding holds, bars, stripes, scanlines, vignette, colour, fish eye and turning off. |  | yes |
| MS_Emboss | Emboss: the Source as a relief lit from the side, its bumps its own luma or another image's. | yes |  |
| MS_EmbossShiny | Shiny emboss: the Source as a relief lit from the side, with highlights. | yes |  |
| MS_EmbossDistort | Distorting emboss: the Source moved by its relief, lit, with highlights. | yes |  |
| MS_EmbossGlass | Glass emboss: the Source seen through a relief of glass, its colours spread from red to blue, lit, with highlights. | yes |  |
| MS_TextureNoiseEmboss | Texture noise emboss: a relief of noise, lit, with highlights, over the Bg. | yes |  |
| MS_Kaleido | Kaleidoscope: the Source in a pattern of mirrors (triangles, squares, diamonds, octagons). | yes |  |
| MS_KaleidoPolar | Polar kaleidoscope: the Source wrapped round a centre, repeated and mirrored. | yes |  |
| MS_KaleidoRadial | Radial kaleidoscope: mirrored wedges of the Source round a centre. | yes |  |

## Time

| Effect | What it does | Overlay | Presets |
|---|---|:---:|:---:|
| MS_Flicker | Makes the image flicker over time: its brightness and colours change randomly, or as a wave, from frame to frame. |  | yes |
| MS_FlickerMatch | Gives the Source the flicker of the Match input: scales it by the Match input's level in a rectangle over Match Level, frame by frame. | yes | yes |
| MS_FlickerMatchColor | Gives the Source the colour flicker of the Match input: scales each channel by the Match input's mean in a rectangle over Match Color, frame by frame. | yes | yes |
