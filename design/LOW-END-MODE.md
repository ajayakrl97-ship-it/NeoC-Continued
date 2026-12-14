# Low-end mode and the system check

Date: 2026-12-09. A selectable graphics mode for older and weaker cards (4 to 8 GB), and a check of the PC at
the start that says what is recommended for it. Research, the design, and what was built. Nothing was run in
game (the PC was in use; this task was not allowed game runs), so every expected gain below is from players'
reports, testers' logs or upstream's figures, and section 7 lists what a weak card has to confirm.

Reading: `design/PERF-RESEARCH.md` (testers' logs by card class; its findings are cited as F1 to F9),
`design/PERF-ROADMAP.md` (items 1 to 8), `design/HYBRID.md` (the switches that exist).

The two rules everything follows:

1. **`default` is the released behaviour, byte for byte.** With `LARP_GRAPHICS_MODE` unset, empty or
   `default`, no code of the mode sets a variable or a settings value.
2. **A mode only fills in what the player has not chosen**, and the system check only says. Nothing is ever
   written to `settings.ini`, and no recommendation is applied by itself.

## 1. Research

### 1.1 What players with weak cards use

From the community's forum channel for settings by PC (73 threads read on 2026-12-09, about 45 of them for
cards with 8 GB or less; regular builds v1.1.6 to v1.3.0, no Neo). Read as data; no names kept. "fps" is what
the players report, without frame generation unless said.

| Card class | Threads | What they settle on | Reported result |
|---|---|---|---|
| 4 GB, no hardware ray tracing (GTX 10) | 2 | a build patched by players (no mesh shaders), FSR ultra performance, frame generation 4x | 8 fps real; ground in shade black without ray tracing; textures slow from a hard disk. Not a card the program supports |
| 6 GB, no hardware ray tracing (GTX 16, RX 5000) | 2 (one of 510 messages) | players' patches; everything of the untested page at low, global illumination high; stream budget 2600; a 32 GB page file | 30 fps at 1080p with falls to 10; lighting wrong; RX 5700: no textures at all |
| 6 GB with ray tracing (RTX 2060, RTX 3060 laptop) | 5 | Series S; 1080p; DLSS balanced; stream budget 2000 to 2800 (2000: textures arrive slowly; 3977: the card is full after 15 minutes); frame generation by an unlocker | 15 to 21 fps in the world, 20 to 25 in scenes; crashes after 15 to 30 minutes with frame generation |
| 8 GB (RTX 2060 S to 2080 S, 3060 Ti, 3070, 4060, 5050, 5060; RX 6600, 9060 XT 8 GB) | about 30 | Series S; 1080p (one: 1664x936); DLSS quality or balanced (two: performance); stream budget 2500 to 3000 (one: 3977 "ends slow textures on Series S"); texture detail 1 level down on laptops; frame generation 2x for the shown rate, or off "because it takes VRAM"; the driver's shader cache at 1024 MB; restart every hour or two as the card fills | 15 to 27 fps; 12 in heavy traffic as a Series X; several: "the upscaler mode barely changes the fps" |
| 10 to 12 GB (RTX 3060 12 GB, 3080, 4070; RX 6700 XT) | 9 | Series S or X; 1080p or 1440p; DLSS quality; frame generation 2x | 17 to 30 fps |
| 16 GB and more | 8 | Series X; 1440p; ultra quality or quality | 25 to 30 fps; one 4060 Ti 16 GB: 16 in the city |

What the same threads say costs the most or helps the most, by how often it is said:

- **The console** (Series S against X) is the largest single lever on 8 GB: "24 to 27 as a Series S, 12 as a
  Series X". It is the launcher the player starts (`series-s.cmd`), so the mode leaves it and the system
  check recommends it.
- **The stream budget** is the tool everybody reaches for (2000 to 3000 MB). Too low and textures stay
  blurred or arrive late; too high and the card fills.
- **The output size** matters for memory (1080p everywhere under 10 GB), **the upscaler's mode hardly for
  fps** (F3 measured the same: 848x480 against 1712x960 rendered, 8 ms apart).
- **Frame generation** gives the shown rate and takes card memory; under 8 GB it is where the crashes are
  reported.
- Outside the program: the game and the cache on an SSD, a page file of 16 to 32 GB on an SSD, the driver's
  shader cache raised, the laptop on its fast adapter ("with the mux switch 20 to 25 fps stable").
- Of the title's own quality keys, players lower ray-traced shadows of moving objects, the ray-tracing
  structure quality and lighting first; nobody reports a measured gain from them.

### 1.2 What drives card memory and frame time on weak cards

From the testers' logs (`PERF-RESEARCH.md` and the same files) and the code:

| What | Evidence | Lever today |
|---|---|---|
| The game with nothing holding it back keeps 10.0 to 10.7 GB on the card (a 16 GB card's log, in the world, as a Series S, at the title's own output size) | measured: `card memory, the system's count` lines | everything below |
| Streamed textures and geometry: the title's pool, 6,236 MB as a Series X and 3,977 MB as a Series S | read: `src/gpu/pager_win.cpp` | `--stream-budget`; under 10 GiB of card memory the layer already lowers it to a third of the smaller of the card and its budget (`auto_stream_budget`): about 2,460 MB on 8 GB, 1,900 on 6, 1,250 on 4. That is what players set by hand in the regular builds |
| Targets sized by the output (back buffers, depth, the G-buffer, history for the upscaler and frame generation) | read: the settings table's `resolution` | `resolution` in settings.ini (start only) |
| Streamed textures kept for later while the card is over its target | read: patch `0002` | `LARP_NEO_CARD_TRIM` (off) |
| No reservation with the system: the budget falls during a session (RX 6600: 7,378 to 6,647 MB) while the use stays, over the budget 97% of the time, the submitting thread standing 8.1 ms a frame (F7) | measured | `LARP_NEO_CARD_RESERVE` (off) |
| Residency priorities on cards under 7 GiB | upstream's figure: 18.35 to 21.64 fps with them off on a 6 GB card | `LARP_RESIDENCY_BY_CARD` (off) |
| The pager spinning once the pool is full: 9 to 44 million refusals a minute in every 8 GB log (F6) | measured | `LARP_NEO_PAGER_PARK`, in the open-extra build only: not available to a mode |
| Ray-tracing structures and their bookkeeping | the layer copies triangle positions into a pool of its own (`host ray tracing: on`); upstream's figure for the counts on the card: graphics-queue time 40.20 to 35.59 ms | the title's `bvh_quality` and `rt_*` keys (untested page); `LARP_NEO_RT_COUNTS_ON_CARD` (release flavor only, unmeasured here) |
| Frame generation's own targets | players' reports only | `frame_generation` in settings.ini; off unless set |
| Pipelines: 6,221 loaded at a warm start, 116 s on one 8 GB PC against 21 to 32 s elsewhere (F8); compile threads take memory on PCs with 16 GB | measured | `LARP_PRELOAD_THREADS` (the launcher's `preload_threads`); the driver's shader cache |
| Frame time itself: 23 to 30 ms that depend on neither draws nor pixels (F3, F4) | measured | none: no setting moves it, which is why a cap of 30 is the honest target on these cards |

### 1.3 Techniques proven elsewhere, against this code

No page was fetched for this section: every "elsewhere" below is **from memory**, and the two Microsoft and
NVIDIA statements are the ones `PERF-RESEARCH.md` section 3 already quotes with their sources.

| Technique (where it is known from) | Here | Gain | Risk | Changes the picture | In the mode |
|---|---|---|---|---|---|
| A smaller streaming pool or texture budget on small cards (engines' texture pool size by card memory; vkd3d-proton's and DXVK's reporting of less memory to the title, from memory) | exists and is on by default under 10 GiB (`auto_stream_budget`); `stream_budget` in options.ini lowers it further | already taken | too low: textures load and drop in turn | yes (detail) | no: the default already does it, and a lower fixed number is the wrong one for half the cards |
| Drop the top texture level (console emulators' and PC ports' "texture quality" as a level bias, from memory) | exists: `texture_detail` (the layer's `cardmem_ask_texture_drop`) | large for memory: the top level is three quarters of a texture | low | yes | `lowest` |
| Reserve the budget, stay under it, evict before making resident (Microsoft's residency guidance; Dawn's 95% rule) | patch `0002`: reservation and the trim exist, off; following a falling budget is item 2 and not built | AMD 8 GB and all 6 GB: the 8 ms a frame stood, 1% lows | low: no picture change | no | `low`, `lowest` |
| Residency priorities by what the card writes, off on small cards (upstream) | `LARP_RESIDENCY_BY_CARD`, off | +18% on 6 GB by upstream's figure | low | no | `low`, `lowest` (acts only under 7 GiB) |
| A smaller output and an upscaler (every engine) | `resolution`, `upscaler`, `upscaler_mode` | memory, not fps (F3) | low | yes | `resolution` in both; the upscaler is recommended by the system check (which one depends on the card) |
| Skip or shrink ray-tracing structure builds when ray tracing is off or low (engines build no BLAS without a ray-traced effect, from memory) | the title decides what it builds; its keys `bvh_quality`, `rt_dynamic_shadows`, `rt_directional_shadows`, `rt_local_shadows` are on the settings table's untested page. The layer has no switch to refuse builds, and a picture without the title's ray-traced lighting is wrong (players' reports on cards without it) | unknown | medium: untested keys | yes | `lowest` only: `rt_dynamic_shadows = off`, `bvh_quality = low`. Refusing builds in the layer: future work |
| Dynamic resolution (consoles, most engines) | not there: the title's `scaling_mode` is a fixed part, and the upscalers take a fixed ratio | would steady the frame time only where pixels are the limit, which F3 says they are not | high | yes | no. Future work at most, and the evidence is against it |
| Lower-precision targets (R11G11B10 for HDR targets, 16-bit depth, from memory) | not safe here: the title's shaders are translated and read the formats they were written for | small | high | yes | no |
| An even 30 instead of an uneven 40 (console practice; a cap at a divisor of the display's rate) | `frame_rate` | pacing: the cap turns 23 to 32 fps into a steady 30 where the card reaches it, and the title's own rate is 30 | low | no (motion only) | `low`, `lowest`: `frame_rate = 30` |
| Asynchronous pipeline creation with the draw skipped (DXVK's async forks, emulators) | patch `0208`, off: it drops draws | stutter | changes the picture | yes | no, never a default |
| Pipelines made ahead and misses on a worker (DXVK's pipeline libraries, emulators' pipeline lists) | patch `0001`, off; it takes memory (64 MB for each GiB past 16) and is unmeasured | stutter | medium: commit on 16 GB PCs | no | no: weak PCs are the ones without the memory. After gate A |
| Fewer compile threads on PCs short of memory | `LARP_PRELOAD_THREADS` unset: the layer's own, lower count under 32 GB | no out-of-memory at the first start | low: a longer first start | no | `low`, `lowest` (by the launcher, NVIDIA package; the AMD package ships `auto` already) |
| No page-file thrash: commit headroom, the page file on an SSD (players' practice; Windows' own behaviour) | outside the program | large where it applies | none | no | the system check's "to do" lines |
| Park a thread that waits for a full pool instead of spinning | patch `0202`, open-extra build only | a core back on 6 and 8 core PCs; upstream p95 66.65 to 56.85 ms on 8 GB | low to medium | no | no, until the patch is in the default series (then it belongs in both modes) |

## 2. The design

### 2.1 One selector

`graphics_mode = default | low | lowest` in the package's `options.ini`. The launcher checks the value and,
for `low` and `lowest`, starts the program with `LARP_GRAPHICS_MODE`. The program owns what a mode is
(`apps/larp/graphics_mode.h`), so a `neo-switches.txt` line or a hand-made start gets the same bundle, and the
unit tests test the bundle itself.

No F10 row was added: the menu is being changed for another pull request, a mode takes effect at the start
only, and the launcher being built shows the system check and applies its lines on confirmation. A restart
row is future work (section 8).

### 2.2 What a mode is

| | `low` (6 to 8 GB) | `lowest` (4 GB) | How it yields to the player |
|---|---|---|---|
| Variables (set where unset; a blank value counts as unset) | `LARP_RESIDENCY_BY_CARD=1`, `LARP_NEO_CARD_RESERVE=1`, `LARP_NEO_CARD_TRIM=1` | the same | a value in the environment or in `neo-switches.txt` stands, also `0` |
| settings.ini values (used where the file leaves the option at `default` and no variable fixes it; the file is not written) | `resolution = 1920x1080`, `frame_rate = 30` | `resolution = 1280x720`, `frame_rate = 30`, `texture_detail = 1 level down`, `rt_dynamic_shadows = off` and `bvh_quality = low` (both untested in game) | a value in the file (or set in the F10 menu, which writes the file) stands; so does the option's variable |
| The launcher's own keys (NVIDIA package) | `preload_threads = high`, the shipped value, is not passed on: the layer's own count | the same | `preload_threads = auto` is the same thing; to force `high` in a mode: `LARP_PRELOAD_THREADS=high` in `neo-switches.txt` |
| The launcher's frame cap | `frame_rate = 60`, the shipped value, is not passed on, so the mode's 30 applies | the same | `30` and `40` (AMD: `120`, `240`) are passed on and win; a cap of 60 in a mode is set in the menu or settings.ini |

Why the two launcher rules: the launcher turns `frame_rate` and `preload_threads` into variables whatever
they say, and a variable wins over everything, so without the rule the shipped `frame_rate = 60` would always
defeat the mode's cap. The program cannot tell a shipped 60 from a chosen 60; the launcher's rule is the
smallest honest answer, it is written in options.ini beside the key, and it has an escape both ways. With
`graphics_mode = default` the launcher sets exactly the variables it set before (checked for both packages).

**Untested in game:** `lowest`'s `rt_dynamic_shadows = off` and `bvh_quality = low` are keys of the settings
table's untested page. Nobody has run them in the game with this program; what they do to the picture and to
the card's memory is not known. They are in `lowest` on players' reports alone (section 1.1) and leave it if a
weak card shows that either does nothing or harm (section 7, point 4).

Not in a mode, and why:

- the console: it is the launcher the player starts; the system check recommends `series-s.cmd`;
- a stream budget: the default is already a third of the card's budget, which is what players set by hand;
- the upscaler: which one depends on the card (DLSS needs an RTX card), and `default` keeps the title's own;
  the system check names it;
- frame generation: off unless the player turned it on, and then it is theirs;
- `LARP_NEO_PAGER_PARK`: not in the default series; `LARP_NEO_RT_COUNTS_ON_CARD`: not in the AMD flavor and
  unmeasured; pipelines ahead: takes memory.

### 2.3 The line in the log

Once, after the settings file was read, on stdout and in the log:

    graphics mode low (LARP_GRAPHICS_MODE): set for this run: LARP_RESIDENCY_BY_CARD=1, LARP_NEO_CARD_RESERVE=1,
    LARP_NEO_CARD_TRIM=1, resolution = 1920x1080; left as you set them: frame_rate = 40 (settings.ini; the mode's
    is 30). Nothing was written to settings.ini

A value that is no mode (`LARP_GRAPHICS_MODE=potato`) is a warning and the default. The settings line of the
start marks a mode's value: `frame_rate=30 (the graphics mode's, not in the file)`.

### 2.4 How a settings value gets in without the file

`hle::settings::set_start_defaults` (before `load`): `load` takes each value where the file has `default` for
the key, as if the file had it, with a mark; `start_default_results` says what became of each (taken, the
file's stands, the variable's stands, no such option). The menu shows the value in use. Choosing another
value in the menu writes that one key, as always; choosing `default` there writes `default`, and the mode
fills it in again at the next start. With no start defaults `load` is the code it was.

## 3. The system check

At each start, after the settings file was read (`apps/larp/syscheck.h`). It asks Windows only: no device is
made, nothing goes over the network, and a question that fails leaves its field unknown. Nothing is
recommended from an unknown value.

| Asked | How | Used for |
|---|---|---|
| The card the layer takes, its vendor, dedicated memory, the budget Windows gives this process | `start::first_card` (DXGI, by GPU preference), as the residency rule | the card class; the note when other programs hold the card's memory |
| Its kind: hardware ray tracing, DLSS | by its name (RTX; GTX and GT; RX from 6000; Arc; UHD). A name the rules do not know is unknown | the upscaler; the note for cards the program is not made for |
| The driver's version, the count of hardware adapters | DXGI (`CheckInterfaceSupport`, `EnumAdapters1`) | said; the note for PCs with two adapters. No minimum version is checked: the release names none |
| Cores, threads, two kinds of cores, dies, the clock | `GetLogicalProcessorInformationEx`, the registry | said; a note for 8 threads or fewer with a large card |
| Memory, free memory, the page file and where it is | `GlobalMemoryStatusEx`, the registry | `preload_threads`; the page-file lines |
| Whether the game's drive seeks | the volume's seek-penalty property, no access taken | "move the game to an SSD" |
| The display's mode | `EnumDisplaySettingsW` | said; a note for a resolution above the display |
| Windows' build, GPU scheduling, Game Mode, mains or battery | `RtlGetVersion`, the registry, `GetSystemPowerStatus` | said; "plug the laptop in"; a note when GPU scheduling is off |
| The driver's shader cache size | not read yet: `nv-profile` was ported (0978c7a) while this was written. The field `shader_heap_mb` and its "to do" line exist and wait for that reading | - |
| Memory speed against its rated speed (the release's advisor reads SMBIOS for it) | not read | future work |

### 3.1 The recommendation

A plain function, `recommend(Profile, Current) -> Advice`. `Current` is what the player has: the mode and
whether they chose it, the console, the launcher's `preload_threads`, and the settings this run gives the
title. An item is a line for options.ini, a line for settings.ini, or a thing to do, each with its reason and,
where the player's value differs, "you have X". A value the player has already is not listed, and neither is
a choice that goes further than the recommendation (a smaller render size, `lowest` on an 8 GB card).

| The PC | Mode | Beside the mode's own values |
|---|---|---|
| card up to 4.5 GiB | `lowest` | upscaler (DLSS on RTX, else FSR), `upscaler_mode = performance`, frame generation off if it is on, `series-s.cmd` |
| card up to 6.5 GiB | `low` | upscaler, `balanced`, frame generation off if it is on, `rt_dynamic_shadows = off`, `bvh_quality = low`, `series-s.cmd` |
| card up to 8.5 GiB | `low` | upscaler, `quality`; a note if frame generation is on; `series-s.cmd` |
| a larger card without hardware ray tracing, or 8 GB of memory or less | `low` | upscaler, `quality` |
| anything else | `default` | nothing |
| 16 GB of memory or less and the launcher's `high` | | `preload_threads = auto` |
| the game on a hard disk | | move it to an SSD |
| no page file (under 32 GB of memory); or under 16 GB of page file with a small card or 16 GB of memory | | turn it on; let it grow |
| on battery | | plug in |

The classes are cut half a GiB above the nominal size because cards report less than it (an 8 GB card: 7,956
to 8,192 MiB). The upscaler modes are what players of each class settle on (section 1.1), not a measured
optimum.

### 3.2 What the player sees

- **play.log**: a block `System check` (the findings, `this run`, `recommended for this PC` with a reason a
  line, notes), and one log line with the time the questions took.
- **stderr**, unless `LARP_NO_ADVISOR=1` (the release's advisor's switch): one `[advisor]` line for each thing
  to do, one that says how many settings are recommended and where they are, and, when the recommended mode is
  not `default`, the mode is `default` and the player did not choose it (`LARP_GRAPHICS_MODE` is not set at
  all), the recommendation itself: `[advisor] This card has 8 GB: graphics_mode = low in options.ini may run
  smoother (README-NEO, "Low-end mode"). It is your choice: nothing was changed.`
- **`recommended-settings.txt`** beside options.ini, written anew at each start: the findings and the lines
  ready to copy, by file. Not written when the program is started outside a package (no options.ini above its
  folder).

### 3.3 For other programs (the launcher)

`syscheck::check(game_dir, current) -> Report{pc, now, advice, probe_ms}` asks the PC and gives the advice
with no output, no file and no log line; `probe` and `recommend` are its two halves. `block`,
`advisor_lines` and `file_text` make the texts from those structs alone. Everything but `probe`, `check`,
`current_run` and `run` is free of Windows calls and takes its PC as a `Profile`, which is how the unit tests
inject one. A launcher fills `Current` from the options.ini and settings.ini it reads; `current_run` is the
running program's own.

## 4. The package

`<dev machine>\larp-v125\neo-t2\lowend.py` (beside `preload.py`), called by `pack.py` and `pack-amd.py` after
`preload`: the `graphics_mode` key of options.ini with its comment ("Recommended for cards with 8 GB or
less: low for 6 to 8 GB, lowest for 4 GB"), the launcher's check of the value, its variable and the two
rules of section 2.2. The packers assert the key, the launcher's lines, and that the packed `larp.exe` reads
the variable (a package of an older commit with the key would be a key that does nothing). The readmes have
"Low-end mode" and "System check".

## 5. Tests

`tests/unit/apps/graphics_mode_test.cpp`: the variable's values; `default` has no switches and no settings;
every switch a mode names is a switch of the start or of the patch table and never the pager's; every
settings value is a choice of a real option, in both flavors; a variable the player set stands (also `0`,
and blanks are unset); through `hle::settings::load` and the title's block: no mode leaves the block and the
results empty, `low` over a default file puts 30 and 1920x1080 into the block without changing a byte of the
file, a value in the file wins, the option's variable wins, a key or value no option has changes nothing; the
line's text.

`tests/unit/apps/syscheck_test.cpp`: cards by name; written PCs (a 4 GB GTX with 8 GB of memory on a hard
disk; a 6 GB laptop on battery with two adapters; an 8 GB RX 6600 with 16 GB, a hard disk and a small page
file; a 12 GB and two 24 GB cards, which get no item, no note, no advisor line and a file that says so); the
one-line recommendation's condition with its three ways out (chosen, to `default` too; the mode on;
`LARP_NO_ADVISOR=1`) and the class boundaries; the player's values compared and left; a PC of which nothing is
known; and this PC asked twice, the second time inside half a second.

## 6. Verification

`neo-step.sh` on the tree of the commit: a clean archive, both flavors (`-DLARP_RUST_SRC=release` and
`amd`), everything built, CTest with `larp_unit`. The launcher's mapping was run on both packages' base files
with the program replaced by a listing of the variables: `default` gives the variables it gave before; `low`
drops `LARP_FRAME_RATE=60` (and `LARP_PRELOAD_THREADS=high` in the NVIDIA package) and adds
`LARP_GRAPHICS_MODE=low`; `frame_rate = 40` is passed on; another word is refused with the launcher's
message.

## 7. To check in game on a weak card

Nothing here was run in the game. In the order that matters:

1. `low` on an 8 GB card and on a 6 GB card, against `default`, the same five minutes: the frame time's p95
   and 1% low, the `card memory` lines (use against budget), the line `graphics mode low ...`, and that the
   picture is the `default` picture at 1080p.
2. The reservation on an AMD 8 GB card (the RX 6600 of F7): whether the budget still falls during a session.
3. `frame_rate = 30` from the mode with frame generation 2x: that the shown rate is an even 60.
4. `lowest` on a 4 GB card: that 1280x720 starts (the UI pool's size for it), and what `texture_detail`,
   `rt_dynamic_shadows = off` and `bvh_quality = low` do to the picture. The two title keys are on the
   settings table's untested page: if either does nothing or harm, it leaves the mode.
5. The mode's values as the F10 menu shows them, and a change there over a mode.
6. The system check's block on a laptop with two adapters, on Windows 10, and on a PC with the game on a hard
   disk; the time it logs (the allowance is 50 ms).
7. The launcher with `graphics_mode = low` and the shipped `frame_rate = 60`: the cap is 30.

## 8. Future work (designed, not built)

- **A restart row in the F10 menu** ("Graphics mode", and "Recommended for this PC" listing the advice and
  writing its settings.ini lines through the menu's own save on confirmation). Left out: the menu is being
  changed elsewhere, and options.ini is the launcher's file, which the program does not write.
- **The pager's park in both modes**, the day patch `0202` is in the default series.
- **The budget followed** (roadmap item 2): a stream budget that falls with the system's, instead of the
  third fixed at the start. It changes texture detail during play, so it stays behind its own switch first.
- **No ray-tracing structure builds in the layer** for a mode below `lowest`: only with a stand-in for the
  title's ray-traced lighting, which is a rendering change and its own project.
- **The driver's shader cache** in the check: fill `Profile::shader_heap_mb` from the reading `nv-profile`
  now has, and name Neo's own command in the "to do" line (it still says a regular build's). **Memory below
  its rated speed** (the release's advisor).
- **Dynamic resolution**: not recommended by the evidence (F3).
