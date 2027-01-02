# Next release: what has changed since 1.2.0

The running list for the next release post. Add a line here when something is merged into `main`. At release time, copy
everything between the two lines marked **POST** into [RELEASE_NOTES.md](RELEASE_NOTES.md) under `# GT4 R-Spec <version>`, then
empty this file for the version after it. The [notes for us](#notes-for-us-not-for-the-post) at the end stay out of the post.

1.2.0's post is in [RELEASE_NOTES.md](RELEASE_NOTES.md) (prepared 2026-12-27, not published yet). A fix merged before it is published goes there.

---

<!-- POST: start -->

### Quick race
- **Time of day**: race at dawn, morning, midday, evening, sunset, dusk, twilight or night, and let the clock run while you race with *Time speed*. Lamps and headlight beams come on after sunset. Courses made for evening or night keep their own light
- **Mod cars' lights** come on at dusk and go off at dawn while the clock runs, on cars that come with a night model. Thanks to [JacobF9K00](https://github.com/JacobF9K00)
- **Smarter drivers**: opponents that practice the course and then race on their own line, at four levels (Easy, Normal, Hard, Professional). They learn a new course while you are on the race's page, and the page shows how far they are, with a progress bar if you start early, and what they learned is kept for next time. Events from the Event creator can have them too (*Smarter drivers* on the event's page), and so can campaigns: one event, every event (*All races*), or as each player likes (**Settings → Views & replays**). Tarmac courses only
- **Point-to-point races**: in a *Custom race*, set *Race* to *Point to point* and choose the start and the finish on a map of the track. Tracks that have a reverse version let you choose the direction too. The race's mini-map shows both places. These races set no lap or course records
- Time of day and smarter drivers are off until you choose them, and both are based on [VeganPizza40](https://github.com/VeganPizza40)'s work in [GT3 Race Edition](https://github.com/VeganPizza40/GT3-Race-Edition). Thank you!

### Controls
- **Steer with the left stick as a GT FORCE wheel**: the stick turns a steering wheel, and the car steers by the game's own rules for it. Turn it on in Controls (*Left stick steers as*), and set its sensitivity and how fast it turns. Each player has their own

### Online
- **Time of day online**: the host picks the time of day and how fast it goes by under Race Rules, and everyone races under the same sky, spectators included. Players on an older version can still join, and see the course's own light
- **Only mod cars from the mod store online**: the car picker, the garage and the CPU cars offer the game's cars and the mod cars that are in the mod store. Other mod cars are not shown and cannot race online, and neither can a store car you have changed yourself. They still work everywhere else. You need to be able to reach gtmods.site the first time
- **Kick until after the next race**: the host can kick a player from their card, and now also keep them out until the next race is over
- **The car picker only shows cars the lobby allows**: the host's power limit, tires, favorites and garage rules, and the PSP cars and LM Restoration patches. It follows along while it is open when the host changes a rule or a player comes or goes. The CPU cars' picker lists the cars everyone in the lobby has
- **New car rules for the host**: minimum and maximum weight, drivetrain (RWD, FWD, AWD, 2WD, or by engine place: FR, FF, MR, RR) and the most front and rear downforce, under Race Rules > Car rules. Garage cars count with their parts and settings. Players on an older version do not see these rules, but the host's game still keeps a car that breaks them from starting

### Mods
- **Mod tracks can have their own lights**: lamps that come on for a night race, or at dusk as the clock runs, and go off by day. They light the road, the scenery and the cars. Modders list them in the track's `.ini` or place them in Blender ([MODDING.md](https://github.com/sxdot/GT4-R-Spec/blob/main/docs/MODDING.md#lights-at-night))
- **Time of day in events and campaigns**: the Event creator and the campaign creator have *Time of day* and *Time speed* for each race. They are saved with the race, and everyone who plays your event gets the same light
- **Point-to-point races in events and campaigns**: the Event creator and the campaign creator have the same choice for each race
- **Hillclimbs**: a track mod can be an open road that starts in one place and ends in another, raced in one run (`open = yes`, see MODDING.md, "Open roads")
- **Mod dealerships in campaigns**: the campaign creator can put every installed mod car at its dealer, or only the dealerships you choose (**Dealers → Mod dealerships**). Body kits are chosen on the dealer's page as in the normal game. Players need the same mods
- **Working dashboards and lap boxes for mod cars**: needles, digital speed, revs and gear, a bar rev counter, a shift light, and a separate box with the lap's time and number ([how to make one](MODDING.md#dash-and-lap_box-working-gauges)). Seen in Spec II's Interior Camera, in your own cameras and from outside; the usual in-car view draws no car, so no dash
- **Place camera, for people who make car mods**: pause an offline race and move a mod car's interior, driver's, bonnet, roof or replay cameras with sliders while you look through them, then save to the car's file. Turn on Settings > Mod builder tools first ([how](MODDING.md#camera-places))
- **A mod's ZIP can be dropped on any R-Spec menu**, not only on Settings
- **The Mods page counts a mod's courses**, and a mod's own page says where each one is in Arcade and Gran Turismo mode ("World Circuits, at the end")
- **A track mod with a wrong picture path can be hosted online**: the picture is left out, where it used to be an error for the host

### Spec II
- **Power and price limits show again**: Clubman League (350 PS), two other events with a power limit (500 and 300 PS) and the events with a price limit showed 0 or nothing in their rules. The limits themselves already held

<!-- POST: end -->

---

## Notes for us, not for the post

### Not in `main` yet: add to the post only once merged

| Branch | What it would add |
|---|---|
| `car-select-layer` | PR 78's car select layer, made for the lobby's older pages: it would have to be redone for the new ones. Its start list and horsepower fixes are in the post |
| `mod-store` | the mod store: gtmods.site's cars, courses, texture packs and more inside the game, with pictures, search, install and updates (docs/specs/mod-store.md). For the post, under Mods: "**A mod store in the game**: R-Spec Menu > Mod store lists the mods of gtmods.site with pictures and descriptions, installs them, and tells you when one you have, installed there or by hand, has a newer version. You choose what to update. Rate mods with 1 to 5 stars, and sort them by the highest rated". The stars need the site's ratings (GT Mod Manager's branch `mod-ratings`). Better once the site has `/api/v1/store/gt4r` (GT Mod Manager's branch `store-api`); without it mods installed by hand are only known by their exact names. HTTPS on Windows, macOS, iOS and Android is written but untried |
| `gt3-physics-option` | an option to race with Gran Turismo 3's physics |
| `gt3-course-roads` | Gran Turismo 3 courses from a mod |
| `android-armv7-gles` | 32-bit Android (on hold, never run on a device) |

### To do before publishing 1.2.0

- [x] (27 December) Set the version in `CMakeLists.txt`, and its notes in RELEASE_NOTES.md
- [ ] Tag `v1.2.0` on `main`: GitHub Actions builds every platform into a draft release
- [x] (27 December) Update the live relay (arch-build) to the one built from `main`: without it races of this version cannot be watched. It interrupts open lobbies, so only on sx's word
- [ ] Set the relays' `latest` and `min_online` to 1.2.0, once the release is out
- [ ] Check that the Watch button on gtmods.site opens a race with the release build

### Known, not fixed

- **Android:** some players see a black screen in the save editor, when a name or a number is typed: the keyboard was on a black page of its own, and many phones drew nothing of the keyboard itself, wherever the app opens one (its clip began above the screen, which phones' Vulkan drivers do not take). It is drawn now, over the page it was opened from, in the save editor, Settings, Quick race, the Event creator and the car picker. Confirmed on a Moto G Power 2026

### Little or not tested

- **Time of day online:** real internet races, and a spectator joining in the middle of a race
- **Time of day:** ray tracing, wet roads, split screen, VR, mod cars with liveries at night, and night on a real Windows or Android device
- **Smarter drivers:** the wait before the race on a phone, and loading a saved replay. A race with them cannot be suspended. They touch walls a little more often than the game's own drivers
- **Both together:** built and unit tested, not raced here
- **Windows, Android, macOS and iOS:** the new menus, lobby, spectating and online replays were only tried on Linux
- **Online:** real internet races with the new version, more than two players in replays and spectating, and a full race with a mod car's own sounds
- **Touch and controllers:** the new keyboard, menus and lobby with a finger or a real pad
- **From upstream:** mouse steering, rumble strength, pit stops in replays and the prize roulette were built but not played here
- **iOS:** the 1.1.1 app has not been confirmed on a device; issue 86 reports that an iPhone cannot read the disc image
