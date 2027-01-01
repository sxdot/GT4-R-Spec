# Working dashboards and lap boxes for mod cars

> This needs a version of GT4 R-Spec newer than 1.2.0. Older versions ignore these sections: the car still works, with
> every object of the dash drawn as you modeled it, standing still.

A mod car with its own body can have a working dash:

- **Needles** for the tachometer and the speedometer
- **Digital numbers** for speed, revs and gear
- **A bar tachometer** that fills as the revs rise
- **A shift light**
- **A lap box**: a separate display with the running lap's time and number, like a Racelogic box

Everything is optional, and you can mix them. The settings are the same as for
[Tourist Trophy R-Spec](https://github.com/sxdot/Tourist-Trophy-R-Spec)'s mod bikes, less `parent`, and with the lap box added.

A finished example to copy is in [docs/examples/example-car-dash](examples/example-car-dash): an open car with all of it.

You need a car mod with its own `.glb` first. See [A car with your own 3D model](MOD_GUIDE.md#4-a-car-with-your-own-3d-model).

## Where players see it

**The usual in-car view does not show it.** In that view the game draws nothing of your own car: no body, no cabin and no
dash. It is the same for every car in Gran Turismo 4. The dash is seen in:

- **Spec II's Interior Camera**, which sits in the cabin. Players turn it on in Spec II's own settings. Put it where your
  driver's head is with `camera_interior` under `[model]` ([below](#the-interior-camera))
- **a camera of the player's own** (*Settings > Views & replays > Your cameras*) set to *Driver's seat*, with the car shown. This works on every
  disc
- **VR**, with your own car shown
- **the chase view, replays and photo mode**, through the glass or over an open car's side

It is drawn up to 40 meters away. Opponents' dashes work as well.

## How it works

1. In your 3D program, make each moving or lit piece of the dash **its own object** and give it a name **without spaces**.
2. Export the car's `.glb` as usual.
3. Add a `[dash]` section, a `[lap_box]` section or both to `cars/<label>.ini` that say what each object does.

Everything else, such as the dial's face, the screen and the lap box's case, stays part of the body.

Positions are in meters, in the same coordinates as `[lamps]`: **x** to the car's left, **y** up from the ground, **z**
forward from the middle of the wheelbase.

**Using Blender?** Blender has Z up, so its numbers need swapping. For a car that faces -Y in Blender and is exported with
**+Y Up** on:

| In the `.ini` | From Blender |
|---|---|
| x | X |
| y | Z |
| z | -Y |

## Quick start: one tach needle

Model the needle pointing at **0**, name the object `tach_needle`, then add:

```ini
[dash]
tach_pivot = 0.36 0.82 0.55
tach_axis = 0 0.26 -0.97
tach_sweep_deg = -240
tach_max = 9000
```

The needle now turns 240 degrees clockwise between 0 and 9,000 rpm.

## Needles

Name the objects `tach_needle` and `speed_needle`. Both take the same settings:

| Tachometer | Speedometer | What it does |
|---|---|---|
| `tach_pivot` | `speed_pivot` | The point the needle turns around: the middle of its hub. **Needed** |
| `tach_axis` | `speed_axis` | The direction the dial faces, pointing **out of the dial toward the driver**. **Needed** |
| `tach_sweep_deg` | `speed_sweep_deg` | How far the needle turns from 0 to the last number. **Negative is clockwise** as the driver sees it. **Needed** |
| `tach_points` | `speed_points` | For an uneven dial, in place of the sweep and the max. See below |
| `tach_max` | `speed_max` | The last number on the dial. `tach_max` is `max_rpm` from `[powertrain]` if you leave it out, and is needed if the file has neither. `speed_max` is needed |

**Finding the axis.** A dial facing straight back at the driver is `0 0 -1`. One lying flat, facing the sky, is
`0 1 0`. Most are in between. For a dial tilted back from upright by an angle:

| Tilt from upright | Axis |
|---|---|
| 0° | `0 0 -1` |
| 15° | `0 0.26 -0.97` |
| 25° | `0 0.42 -0.91` |
| 35° | `0 0.57 -0.82` |
| 45° | `0 0.71 -0.71` |

The length doesn't matter, only the direction.

**Finding the sweep.** Measure the angle on the dial between 0 and the last number, going the way the needle
moves. If 0 is at 7 o'clock and the last number is at 5 o'clock, that is 300 degrees, so `-300`.

**Why `tach_max`?** Many dials go past the redline. A car that revs to 8,000 may have a dial numbered to
9,000. Without `tach_max = 9000`, its needle would read too high.

**Uneven dials.** If the numbers aren't evenly spaced, list points as `reading:degrees` in place of `sweep_deg`
and `max`:

```ini
tach_points = 0:0 3000:-50 6000:-140 9000:-240
```

- Degrees are counted from **the pose the needle has in your `.glb`**, not from straight up
- Negative is clockwise, as with the sweep
- Use 2 to 32 points, with the readings rising. The needle moves evenly between them and stops at the ends
- A needle modeled pointing at 0 starts with `0:0`. One modeled straight up on the same kind of dial would use
  `0:120 9000:-120`

`speed_points` works the same way, in `speed_units`.

## Digital numbers

You make **one picture** with all the digits, and **one flat rectangle** for each digit on the dash. The game
picks which digit each rectangle shows.

**The picture** is a PNG with 11 cells of equal width, side by side:

```
0 1 2 3 4 5 6 7 8 9 N
```

`N` is for neutral. Make the background transparent. 704 x 96 pixels, so 64 x 96 a cell, is a good size.

**The rectangles** each need a UV map that fills the whole 0 to 1 square, the right way up. In Blender, a new
plane is already mapped that way. **Don't lay them out along the strip**: every rectangle
uses the same full square, and the game picks the cell. The gear uses the same picture: 1 to 6 are the normal
digits and N is the last cell.

Name them whatever you like, then list the names **from left to right**:

```ini
[dash]
digits = images/digits.png
speed_units = kmh
speed_digits = speed_1 speed_2 speed_3
rpm_digits = rpm_1 rpm_2 rpm_3 rpm_4 rpm_5
gear_digit = gear
```

| Setting | What it does |
|---|---|
| `digits` | The picture for every number on the dash |
| `speed_digits` | The speed's rectangles, left to right |
| `rpm_digits` | The revs' rectangles, left to right |
| `gear_digit` | One rectangle: the gear, or N. Blank in reverse |
| `gear_reverse` | An object of its own, an R for example, shown in reverse in the same place |
| `leading_zeros` | `yes` shows 087, `no` shows 87 with the first place blank. `no` if you leave it out |
| `speed_digits_picture`, `rpm_digits_picture`, `gear_digits_picture` | A different picture for one of them, with the same 11 cells |

Cover any numbers printed on your model's own screen, or they will show behind yours. A dark flat panel works
well: put it just above the screen, and the digits about 1 mm above the panel.

A number too big for its places shows all nines, so give the speed three places and the revs five.

## Speed units

```ini
speed_units = mph
```

- `kmh`: always km/h. Used if you leave it out
- `mph`: always mph
- `player`: whichever the player has chosen in the game

This sets the units of the speed numbers and of `speed_max`. Don't use `player` with a needle, because the
numbers painted on the dial can't change.

## Bar tachometer

Make each segment its own object, then list them **from the first to light to the last**:

```ini
[dash]
tach_bar = bar_01 bar_02 bar_03 bar_04 bar_05 bar_06 bar_07 bar_08
tach_bar_range = 2000 8000
```

`tach_bar_range` is the revs where the first segment lights, then the last. The others are spaced evenly
between them. If you leave it out, it runs from 0 to `max_rpm`.

A segment is shown only while it is lit. To see the unlit ones, model dark copies just behind them as part of
the dash.

## Shift light

```ini
[dash]
shift_light = shift
shift_rpm = 8200
shift_blink = yes
```

| Setting | What it does |
|---|---|
| `shift_light` | The object to show |
| `shift_rpm` | The revs it comes on at. **Needed** |
| `shift_blink` | `yes` flashes, `no` stays on. `no` if you leave it out |

Like the bar, it is shown only while lit.

## Lap box

A `[lap_box]` section makes a display of its own, apart from the dash: the time of the lap being driven, and the lap's number.
It can stand on the dash, hang from the windshield or be part of the main screen, with or without a `[dash]` section.

For a box that reads `3:22.1` and `Lap 01`:

```ini
[lap_box]
digits = images/box.png
time_format = m:ss.t
time_digits = time_m time_s1 time_s2 time_t
lap_digits = lap_1 lap_2
```

| Setting | What it does |
|---|---|
| `digits` | The picture for both numbers, made as [above](#digital-numbers): 11 cells, `0` to `9` and a last one that is not used here |
| `time_format` | How the time is written. `m:ss.t` if you leave it out. See below |
| `time_digits` | One rectangle for each **digit** of the time, left to right. None for the colon and the point |
| `lap_digits` | The lap number's rectangles, 1 to 3 |
| `lap_leading_zeros` | `yes` shows 01, `no` shows 1 with the first place blank. `yes` if you leave it out |
| `time_digits_picture`, `lap_digits_picture` | A different picture for one of them |

| `time_format` | Shows | Rectangles |
|---|---|---|
| `m:ss` | 3:22 | 3 |
| `m:ss.t` | 3:22.1 | 4 |
| `m:ss.tt` | 3:22.19 | 5 |
| `m:ss.ttt` | 3:22.199 | 6 |

Write `mm` in place of `m` for two places of minutes (one rectangle more): the first is blank under ten minutes.

- **The colon, the point, the word "Lap" and a power light** do not change, so model them as part of the body. Give them a
  material with `light` in its name and they glow like the digits.
- The time starts again at every new lap, and stops at 9:59.9 (99:59.9 with `mm`). Before the start it reads 0:00.0.

## Colors and glow

Numbers, bar segments and the shift light glow, so they can be read at night. Their colors come from your digits picture and
your materials: make the last bar segments red for a redline, for example. Needles are lit like the rest of the car.

Parts of the body with `light` in their material's name show about twice as bright as you picked them in a race, as all lamps
do. Choose a darker color for a colored one, such as a green power light, or it turns pale.

## The Interior Camera

```ini
[model]
camera_interior = 0.36 1.08 -0.25 -6 60
```

The eye's `x y z`, then how far it looks up (negative: down) and its field of view in degrees. The last two are optional. Model the cabin
so that it looks right from there: this camera sees everything you modeled.

## Complete example

Objects: `tach_needle`, `speed_1` to `speed_3`, `gear`, `gear_r`, `shift`, `time_m`, `time_s1`, `time_s2`, `time_t`, `lap_1`,
`lap_2`

```ini
[dash]
tach_pivot = 0.36 0.82 0.55
tach_axis = 0 0.26 -0.97
tach_sweep_deg = -270
tach_max = 9000

digits = images/digits.png
speed_units = player
speed_digits = speed_1 speed_2 speed_3
gear_digit = gear
gear_reverse = gear_r

shift_light = shift
shift_rpm = 8200
shift_blink = yes

[lap_box]
digits = images/box.png
time_digits = time_m time_s1 time_s2 time_t
lap_digits = lap_1 lap_2
```

## If something looks wrong

| What you see | What to check |
|---|---|
| The needle turns the wrong way | Change the sign of `sweep_deg`, and check the axis points toward the driver |
| The needle swings around in a circle or leaves the dial | The pivot isn't at the middle of its hub. In Blender, check you swapped the numbers |
| The needle sinks into the dial or lifts off it | The axis doesn't match the dial's tilt |
| The needle reads wrong everywhere, but right at 0 | `tach_max` or `speed_max` isn't the last number on the dial, or the sweep is off |
| The needle is wrong at 0 | It wasn't modeled pointing at 0 |
| Numbers are backward or upside down | The rectangle's UV map is flipped |
| Numbers are in the wrong order | List them left to right **as the driver sees them** |
| Half of one digit and half of the next | The picture's 11 cells aren't the same width |
| Other numbers show behind yours | They are printed on the model's own screen. Cover it with a dark panel |
| Numbers flicker | The rectangle is touching the screen behind it. Move it 1 mm toward the driver |
| Nothing moves | The object's name doesn't match the `.ini`, or was joined to another object |
| The dash is not there in the in-car view | The game draws no car in that view. See [Where players see it](#where-players-see-it) |

The dash reads 0 and N in the menus, and the lap box 0:00.0.

If an object or a picture in the `.ini` can't be found, the rest of the dash still works. Pictures can be at most 2048
pixels on a side. A mistake in the settings themselves, such as a `shift_light` with no `shift_rpm`, leaves the whole car out of
the game until it is fixed. Both are explained on the **Mods** page (**R-Spec Menu > Mods**, then your mod) and in `gt4r.log`, in the game's data folder.
