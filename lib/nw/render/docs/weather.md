# Area weather

An area has one current sky. A native weather track describes how that sky
changes. The viewer samples it at elapsed seconds, independently of the
daylight cycle. Live clients use the continuous server tick divided by
ticks per second. Preview sessions use their playback time. Reloading at
the same server tick recovers the same weather without replaying a simulation.

## Try it

Edit the saved settings under **Properties → Weather** in the
[area editor](../../../../tools/client/docs/editing.md#area-weather). To try a
local override, search the command palette for `weather` or press Backtick
in the editor or live play. Try one line at a time in an exterior area.

```text
area.weather.rain 0.15
area.weather.rain 1
area.weather.toggle
area.weather.toggle
area.weather.snow 0.2
area.weather.snow 1
area.weather.wind -0.3 0.4
area.weather.wind 0 0
area.weather.wind auto
area.weather.clear
area.weather.auto
```

Toggle once to clear the sky, then again to recover the previous strength
or resume automatic weather. Rain and snow default to half strength when
called without arguments. The compact form `area.weather snow:0.2` also works.

To see the transitions in live play, [run the scout encounter](../../../../tools/client/docs/playtests.md#replaying-the-scout-conversation).
The 26-second loop includes mixed rain and snow and a wet clearing spell.

The strength from 0 to 1 sets both precipitation and wind speed in these
presets. For example, `area.weather.snow 0.2` gives a breeze at one fifth of full
strength. The previews also set cloud cover, haze and surface wetness.
Use `area.weather.wind` with two finite world-axis components in the unit disk.
The vector (-0.3, 0.4) blows at half strength. Zero on both axes gives calm air.
This override feeds the same wind input as the native track. It persists
across changes to precipitation.
`area.weather.wind auto` releases only wind. `area.weather.auto` clears both overrides.

Clouds and cloud shadows move with the displayed wind. Setting both components
to zero holds them in place. Reversing direction moves them back from their
current position. Displacement follows the local animation clock, so clients
can share a forecast and see different cloud positions after joining at
different times. Changing the day/night phase leaves that displacement intact.

Cloud cover dims sunlight and moonlight while the day/night cycle controls
the fade of cascaded shadows at dawn and dusk. Heavy fog can still hide
distant shadows. If nearby objects cast no shadows even under clear skies,
check **Sun Shadows** and **Moon Shadows** under **Properties → Weather**.

Only your viewport changes. The area clock keeps running, so `auto`
returns to the current point in the forecast. In `mudl area`, open
**Weather** and check **Override area weather** to vary individual channels.
For repeatable headless captures, use the same presets in the environment.

```sh
ROLLNW_VIEWER_WEATHER=rain:0.7 ./build/tools/mudl/mudl area-benchmark pl_coastrd_002 \
  --module ../the_awakening --camera custom --camera-position 12,62,9 \
  --camera-target 27,54,0 --area-time 11 --frames 5 --warmup 3 --step-ms 16 \
  --width 960 --height 540 --screenshot /tmp/coast.png
```

An explicit viewport override wins over the environment. Unset
`ROLLNW_VIEWER_WEATHER` to use the module. Invalid command inputs leave
the previous preview intact. Invalid environment values log a warning.

## Author a storm

Add `weather_track` at the top level of a native `.caf.json` file, beside
the existing `weather` object. The example builds clouds before the first
drops, moves from rain to sleet to windblown snow, and leaves the ground
wet while the sky clears.

```json
{
  "weather_track": [
    { "seconds": 20, "wind_x": 0.12 },
    { "seconds": 12, "wind_x": 0.35, "cloud_cover": 0.75, "haze": 0.12 },
    { "seconds": 25, "wind_x": 0.7, "wind_y": 0.3, "cloud_cover": 1, "haze": 0.55, "rain": 1, "lightning": 0.5, "wetness": 0.95 },
    { "seconds": 15, "wind_x": 0.6, "wind_y": 0.3, "cloud_cover": 0.85, "haze": 0.4, "rain": 0.35, "snow": 0.35, "wetness": 1 },
    { "seconds": 20, "wind_x": 0.8, "wind_y": 0.6, "cloud_cover": 1, "haze": 1, "snow": 1, "wetness": 0.8 },
    { "seconds": 35, "wind_x": 0.2, "cloud_cover": 0.35, "wetness": 0.75 }
  ]
}
```

Each key is a full state. Omitted channels default to zero. The required
`seconds` sets the eased transition time **from this key to the next**.
The last key transitions to the first. A single key holds indefinitely.
Use two identical keys for a hold between transitions. An empty or absent
track selects imported weather. Explicit tracks apply indoors too.

| Input | Meaning |
| --- | --- |
| `seconds` | 0.1 through 86,400 real seconds per segment |
| `rain`, `snow` | Independent precipitation intensities, each 0 through 1 |
| `wind_x`, `wind_y` | Horizontal motion in world axes, vector length at most 1 |
| `cloud_cover` | 0 through 1, affects sky, direct and ambient light, moving shade and water |
| `haze` | 0 through 1, additional distance extinction even with authored area fog disabled |
| `lightning` | 0 through 1 chance per 12 second interval of a brief light pulse |
| `wetness` | 0 through 1 surface darkening and specular response on upward faces |

A track contains at most 64 keys. Invalid lengths, nonfinite values and
out-of-range channels fail validation. Area views set RNWV v1 area flag
`0x08` for a nonempty track. Directly after the legacy weather block,
a little-endian u32 count precedes 36-byte rows of nine f32 values in the
table's order. The owning snapshot and prepared scene each retain their
own copy. No per-tick weather messages are needed. Legacy area packets
keep their original bytes. Older clients reject the new flag.

## Imported areas

Legacy rain and snow fields supply independent probabilities in percent.
Each 120 second forecast samples occurrence and a separate strength.
Clouds can build before precipitation, and wetness can trail it. Wind
levels 0, 1 and 2 map to calm, half and full strength before storm winds.
Lightning uses its own percentage. Legacy interior areas are sheltered.
Outdoor underground areas with an explicit snow chance retain it.
The forecast is deterministic for a given area size and time. Equal-size
areas with the same settings share a forecast.

## Rendering boundaries

The outdoor sky fills pixels left at clear depth. Rain and snow each
submit one instanced draw when active, with up to 24,576 depth-tested
quads per kind. The CPU sends 112 bytes of draw constants per active
kind. The shader repeats a 26 m volume with near and far fades around
the camera. Two waves displace nearby drops and flakes together along
and across the area wind. Calm air leaves only gravity and individual
flake flutter. Streaks follow the direction of motion in world space.
The server clock synchronizes weather strengths. Individual flakes,
gusts and waves animate in local scene time.

Wetness uses surface orientation as an exposure estimate. The depth test
hides precipitation behind visible geometry. A roof in an exterior area
does not block the generation of drops beneath it. Snow does not build up,
and lightning currently affects lighting only.

## Water

### Liquid materials

The [Tiles panel](../../../../tools/client/docs/editing.md#terrain-and-tiles) styles
the original mesh in place. Unedited tiles retain the source shader, including
opaque procedural pools. A style is scoped to the placed tile instance. The
shared model, collision and authored light slots stay unchanged. The water
pass also draws styled pools in areas with no conventional water.

Crusted lava exposes bright seams between cooling plates. Flowing lava
stretches the wave texture along a fixed world direction and moves the
fine streaks faster than the broad bends. The current stays continuous
across rotated tiles. The shore field darkens the edges. It does not
steer the flow around obstacles.

Both lava styles emit light. With area lights enabled, the viewer also
adds one diffuse light per lava tile with horizontal liquid geometry.
At load or tile edit, XY bounds of liquid mesh pieces weight the centre
in model space. Tile placement moves that centre into the world. Placing
the light 1.4 m below it favors the sides of rocks and characters over
the tops of paths. Narrow patches have less reach. The light is steady
and unshadowed, so it can bleed through thin walls. It uses the existing
Forward+ pass and takes no shadow slots.

Custom tints use the same linear RGB on the surface and the light. During
a picker drag, the viewer updates existing colors in place. Black keeps
the row for subsequent previews and Forward+ skips it.
Restoring the original material removes the derived light.

Native CAF stores an optional unsigned `liquid` word per tile. Zero or
absence inherits the source material. Bits 0–2 are 1 water, 2 glacial,
3 silt, 4 blood, 5 slime, 6 crusted lava or 7 flowing lava. Bit 3 enables
a 24-bit sRGB color in bits 4–27 (RRGGBB). The loader rejects invalid
tags, high bits, a color without the tint flag or a nonzero word on a
void tile. The native profile column is
appended after `srclight2`. Each affected RNWV v1 payload adds a little-endian
32-bit word after each tile row, signaled by bit 4 on area snapshots,
bit 0 on tile deltas or bit 1 on membership updates. All-zero payloads
retain the previous tile row layout. A full row with a missing word resets
a previous override. Use a matching server and client for the new field.

### Waves and shoreline

Water keeps the authored mesh. Wave slopes use world coordinates so
adjacent tiles can have different orientations and triangle counts.
Wind moves the shorter waves using the same accumulated displacement as
clouds. A gust changes their speed without resetting their phase. Rain
adds rings. Snow affects highlight width without spawning rain impacts.

Whitecaps form on the forward slope of high swells as wind increases.
At a hull or bank represented in the shore map, the wash spreads and
recedes with wave height. Water, glacial water and silt share this foam.
Blood and slime keep their own surface films.

Above 0.44 wind strength at quality 1 or higher, short waves break up
the foam left by a passing swell. The shader estimates where the long
waves broke or reached the bank 0.25 seconds earlier using their current
phases. It keeps the stronger of fresh and fading foam at each pixel.
This approximation uses no frame history and skips the trail when the
wave texture is unavailable.

Water samples the directional shadow map at the height of the swell.
Away from sun glints, the wave slope shifts that sample to approximate
refraction. Shadows lose contrast in open water but still shade glints
and foam at full strength. A shadow on the water does not darken the
reflected sky or banks.

The renderer shares one 128 × 128 linear RGBA8 texture with eight mip
levels. RG store signed slopes, B stores height and A stores crest detail,
all biased by 0.5. The analytic swell remains available if upload fails.
At default quality, water samples two wave scales. Nearby foam takes one
additional filtered sample from that same texture. Its fine strands fade
out as the pixel footprint grows from 2 to 10 cm. Setting
`ROLLNW_VIEWER_WATER_QUALITY=0` uses one scale and skips rain rings and
bank reflections. Values 2 and 3 add a finer third scale. Flowing lava
uses two samples of the shared texture at quality 0 and four at higher
settings. Crusted lava uses one and three respectively.

An area load or committed tile change builds a single shore map from
cached tile triangles. Over a liquid surface, foam follows the lines where
solid faces cross a plane 5 cm above the water. This includes vertical
piers and sloping hulls. Raised decks and bowsprits can still reflect
without creating foam underneath. Outside the liquid surface, raised
ground counts as land. Both cutaway groups are omitted.

The viewer owns the texture for the life of those tile records. Each axis uses
64 samples per ten-metre tile, reduced uniformly to fit within 1024 × 1024.
The origin is world XY zero. Red stores distance to land up to 8 m and
green stores relief up to 16 m. Blue and alpha are unused. The field
shapes sheltered ripples, shallow color, foam and a three-sample estimate
of reflected terrain. Moving objects and their colors are absent from it.
The water pass reads no scene color or depth and adds no render target.

The reference plane comes from horizontal water meshes weighted by their
XY bounding area. Relief starts 5 cm above that plane. Water more than
10 cm from the reference uses open-water shading, as do scenes without
usable bank geometry. The material stays opaque where a tile has no bed.
See the [comparison procedure](../../../../issues/water-quality.md) for
camera positions and remaining hardware checks.
