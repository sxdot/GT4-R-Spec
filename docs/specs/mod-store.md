# The mod store

The mods of [gtmods.site](https://gtmods.site) for this game, in the game: looked through as cards with pictures, searched, installed,
and followed for newer versions. R-Spec Menu > Setup > Mod store, or Settings > Mods > Mod store.

## Parts

| File | What |
| --- | --- |
| `src/gt4r/store/catalog.*` | the site's answers read and checked, kinds, search, order, which version is newer |
| `src/gt4r/store/votes.*` | the player's own stars, and the key they are given with |
| `src/gt4r/store/records.*` | which mod of the site a mods folder came from |
| `src/gt4r/store/http*.cpp` | HTTPS: libcurl (Linux, macOS), WinHTTP (Windows), CFNetwork (iOS), HttpsURLConnection (Android, `GT4Activity`) |
| `src/gt4r/store/worker.*`, `store.*` | the threads; list, pages, pictures, downloads, installs |
| `src/gt4r/app/mod_store.*` | the one store the app has, what is installed, the word that there are updates |
| `src/gt4r/app/screen_store.cpp` | the page |
| `src/gt4r/app/star_row.*` | stars drawn to the half, and the box to give them in |
| `projects/rspec`, page `store` | the cards on the game's own menus (`rspec-menu-pages.md`) |

## What the site is asked

| Request | For |
| --- | --- |
| `GET /api/v1/store/gt4r` | the whole list in one answer: `{"mods":[...]}` with author, number of pictures and upload time |
| `GET /api/v1/mods?game=gt4r&before=...` | the same list 50 at a time, when the site answers 404 to the first (it has no authors) |
| `GET /api/v1/mods/gt4r/<slug>` | a mod's description, changes, license and author |
| `GET /api/v1/versions/<id>/thumbnail`, `/screenshot?picture=1..5` | pictures |
| `GET /api/v1/versions/<id>/download` | the ZIP |
| `POST /api/v1/mods/gt4r/<slug>/rating` | the player's stars: `{"stars":4,"voter":"<64 hex digits>"}` |

The site is never told what is installed: the whole list is taken and compared here. It is kept in the data folder
(`mod-store-list.json`). Opening the page asks again. At the game's start it is asked only when a mod is installed,
`[store] update_check` is not `off`, and the kept list is over 12 hours old.

Online only the store's mod cars race (`ModStore::online_problem`, asked by `net::Lobby::patch_problem` through
`store_problem`; `app/online_mod_cars.cpp`). A player's own car must have its label in the site's list and its folder matched
to a mod of the site (or be one fetched for a race); another player's goes by its label. The list is asked for, whatever
`update_check` says, once a lobby has a mod car to ask about; until it is here no mod car is offered.

Mods of another game, and entries with an odd slug, size, id or checksum, are left out.

`GT4R_STORE_URL` asks another address (https, or http on 127.0.0.1 for tests).

## Ratings

A mod in the list has `"votes"` and, with votes, `"rating"` (the average, to the nearest half) and `"rating_score"`. The cards and the panel
show the stars at the foot of the picture, or "Not rated yet". Without `votes` the site has no ratings (an older one): the store then
shows no stars, offers no vote, and Select passes over "Highest rated".

- **Highest rated** is the site's `rating_score`: (stars + 5 x 3.5) / (votes + 5), so one 5 comes below many good votes. Unrated mods are last.
- **Voting:** a mod's page > Your rating. 1 to 5; giving another replaces it, and it can be taken back. A vote is for the mod, not for
  a version.
- **Who:** the first vote makes a random secret in `mod-store-votes.json` in the data folder, which also keeps the votes given. What is sent
  is the SHA-256 of the secret and the mod's slug (`voter_key`): always the same for this copy of the game and this mod, different for
  every mod, and not traceable to a person, a name or a computer. The site keeps a hash of it. A new data folder is a new voter, so the site also limits
  new voters by address: 3 for a mod in 30 days, 60 votes an hour. It keeps addresses for this in memory only.
- A vote that fails says why and changes nothing. It is never sent again by itself.

## Safety

- HTTPS only, redirects too. The certificate is always checked, against the system's own list.
- A download goes to `mods-download/<slug>.zip` in the data folder, never into memory. Free space for twice its size is checked first.
- The size and SHA-256 must be the list's. A connection that breaks is taken up where it broke, up to four times without getting on.
- Then the game's own ZIP install (`vfs/mod_archive.h`): paths that lead out of the folder are refused, everything is unpacked
  beside the mods folder, and only a whole mod moves in. The old version stays until then, and comes back when the move fails.
- Cancelling works at every step until the move. What is left of a download is deleted, also at the next start after a crash.
- An install waits while a race is on: only a page of the R-Spec Menu or the store lets it go on.
- Pictures: at most 12 MB as a file and 4200 pixels a side; a damaged one is shown as "No picture". 90 small and 4 large ones
  are kept as textures.

The site gives one download at a time to an address (429 otherwise): the store has a queue, waits 40 seconds, then says so.

## Updates

Each folder the store installs gets a small file, `.gtmods-store.json`: the site's slug, version number (its id), version name and
checksum, and the version the folder's own `mod.ini` had. It goes away with the folder.

- An update is a version on the site with a higher id and another checksum, whose name is not an older version's.
- A folder without the file was installed by hand, or changed by hand since (its `mod.ini` has another version). It is compared with the
  site's list: next section.
- Installing over a folder that did not come from the same mod asks first.
- When a new version's folder has another name, the old folder is removed after the new one is in.
- Nothing is ever downloaded or updated without the player's choice. The notice is the store's tile in the R-Spec Menu, which reads
  "Mod store: 2 updates", and the row in Settings > Mods.

## Mods installed by hand

They are followed too, without a download (`src/gt4r/store/match.*`, on a thread, whenever the mods folder or the list changes). The
site's list has, for each mod's newest archive, the folders the game would make of it:

`"folders":[{"id":"bmw_m3","name":"BMW M3","version":"1.0","print":"2f73...","cars":["bmw_m3"]}]`

`print` is the first half of the SHA-256 of the sorted lines `path<tab>size<newline>` of the folder's files, without `mod.ini` (the game
writes the mods' order in it) and hidden files. `cars` are the labels of its `cars/*.ini`. The site makes them in its `modfolders` package;
both sides have a test with the same folder and print.

| A folder here | Counts as |
| --- | --- |
| has the print of a site's folder | that version, for certain. It is remembered in `mod-store-known.json` in the data folder, so a later upload is seen as an update even when its author did not raise the version in `mod.ini` |
| has the same cars (or some of them, and the same folder or mod name), or for a mod without cars the same folder **and** mod name | that mod. An update when its `mod.ini` has a lower version than the site's; else "not the site's file", without a claim which is newer |
| matches several mods | the one most of whose folders are here (a car on its own, or in a pack); none when they are equal |
| matches none | listed under "Not found on gtmods.site" |

- Mods whose folders the site has not said are matched by their exact name, when only one has it.
- Nothing is written into the folders. Folders named `dl-...` (cars fetched for a race online) are left alone.
- Replacing a copy that is not certainly the site's own file asks first: the player's own changes would be lost. When the new version's
  folder has another name, an old folder installed by hand is only removed if it has cars; wheels may be another mod's too.

## Checks

`tests/test_mod_store.cpp` (answers, versions, records, and whole installs from a server of the test's own: updates, broken and damaged
downloads, cancel, offline, votes) and `tests/test_rspec_page.cpp` (the page's script). By hand: `--screen store`, with `GT4R_STORE_URL`.

Only the Linux part has been run. Windows, macOS, iOS and Android are written but not built or tried yet.
