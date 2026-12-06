<p align="center">
  <img src="docs/images/logo.png" width="112" alt="StageKit logo: a white screen outline with a violet tile in its lower right corner, on a dark square">
</p>

<h1 align="center">StageKit</h1>

<p align="center"><b>Quality-of-life tools for OBS Studio: ramping blur, backgrounds, shadows and easy positioning, without chains of filters and nested scenes.</b></p>

<p align="center">
  <a href="https://github.com/TechSavageWorks/StageKit/releases"><img src="https://img.shields.io/github/v/release/TechSavageWorks/StageKit?include_prereleases&label=pre-release&color=7b61ff" alt="Latest pre-release"></a>
  <img src="https://img.shields.io/badge/OBS%20Studio-31%2B-302e31" alt="OBS Studio 31 or newer">
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20%7C%20Ubuntu-302e31" alt="Windows, macOS and Ubuntu">
  <img src="https://img.shields.io/badge/license-GPL--2.0-1f6feb" alt="GPL-2.0">
  <img src="https://img.shields.io/badge/price-free-ff8b17" alt="Free">
</p>

<p align="center">
  <a href="#download">Download</a> · <a href="#getting-started">Get started</a> · <a href="#features">Features</a> · <a href="#screenshots">Screenshots</a> · <a href="#updates-and-settings">Updates</a> · <a href="#development">Development</a>
</p>

<p align="center">
  <img src="docs/images/stagekit-dock.png" width="900" alt="The StageKit dock's five tabs side by side: Place, Arrange, Copy, Effects, and Standby &amp; Ambient">
</p>

> **Full guide:** every filter, source, transition, dock and Stream Deck key, with all its settings, is in the **[StageKit user guide](docs/USER_GUIDE.md)**.

## Features

StageKit is for streamers who build their scenes by hand. Each tool replaces a setup that normally
takes several filters, source clones or wrapper scenes. Everything can be triggered from OBS itself,
from hotkeys, or from the Stream Deck OBS Studio plugin's *Filter* and *Source* keys.

<table>
  <tr>
    <td width="33%" valign="top"><h3>🌫️ Looks</h3>Ramping blur in seven types, shadows, glows, animated outlines, shaped corners and a colour key that tunes itself.</td>
    <td width="33%" valign="top"><h3>🎮 Captures</h3>One Game Capture that finds the running game, window switchers, and a fixed frame for any emulator's image shape.</td>
    <td width="33%" valign="top"><h3>📐 Positioning</h3>Fit sources into the free space, glide them to saved spots in every scene, and line up, resize and snap by what is drawn.</td>
  </tr>
  <tr>
    <td valign="top"><h3>✨ Transitions</h3>Morph, Make Room and Fade and Zoom, for a change of scene and for single sources shown and hidden.</td>
    <td valign="top"><h3>🎛️ Modes and views</h3>Named modes, linked eye icons and a StageKit Views control panel, with matching Stream Deck keys.</td>
    <td valign="top"><h3>🖼️ Backgrounds</h3>A drifting Ambient Background, one standby image set once, and a Countdown Timer source.</td>
  </tr>
</table>

### Looks

- **Blur** (filter): blurs a source in and out smoothly. Seven types: Gaussian, Dual Kawase, Box,
  Pixelate (in seven cell shapes), Radial, Motion and Temporal. [Blur](docs/USER_GUIDE.md#blur)
- **StageKit Smart Key** (source filter): automatically samples a coloured screen, removes it with a
  shadow-tolerant matte, and cleans spill and edges. [Set up Smart Key](docs/USER_GUIDE.md#stagekit-smart-key)
- **Shadow, Glow & Outline** (filter): drop shadow or glow, in a colour or in the image's own moving
  colours, an outline, a panel behind the source, and rounded corners, with no wrapper scene. [Shadow, Glow & Outline](docs/USER_GUIDE.md#shadow-glow--outline)
- **Corners & Edges** (filter): rounds, cuts, notches or scoops a source's corners, trims and softens
  its edges and gives it a border. A shadow added after it takes the same shape. [Corners & Edges](docs/USER_GUIDE.md#corners--edges)
- **Zoom** (filter): zooms smoothly into a point of a source and back out. [Zoom](docs/USER_GUIDE.md#zoom)

### Backgrounds, standby and timers

- **Ambient Background** (source): a soft, drifting backdrop built from an image or another source,
  optionally tinted by whatever capture is live. [Ambient Background](docs/USER_GUIDE.md#ambient-background)
- **Standby image**: one image, chosen once, shown on the start scene and used by the background. [Standby image](docs/USER_GUIDE.md#standby-image)
- **Countdown Timer** (source): count down for a duration or to a date and time, or count up. Control the on-stream source or a private timer in the StageKit Timer dock. [Set up a timer](docs/USER_GUIDE.md#countdown-timer)

### Captures and framing

- **Auto Frame** (filter): gives a game or emulator capture a fixed frame and fits any resolution inside
  it, so one scene serves every image shape. [Auto Frame](docs/USER_GUIDE.md#auto-frame)
- **Fit to Space** (scene filter): one capture for every shape. An image with the screen's shape fills it;
  an emulator's squarer image floats centred inside a margin. [Fit to Space](docs/USER_GUIDE.md#fit-to-space)
- **Automatic Window Switcher** (filter): one Window Capture follows several apps, taking whichever of
  them you are using. [Automatic Window Switcher](docs/USER_GUIDE.md#automatic-window-switcher)
- **Auto Capture** (filter): one Game Capture finds whatever game is running, windowed or full-screen,
  with no list of games to keep. Windows only. [Auto Capture](docs/USER_GUIDE.md#auto-capture)
- **Automatic Source Switcher** (scene filter): a scene has a capture for each of several apps, and the one you are
  using is shown, with a fade. The last one stays while something else is in front, and an earlier
  one comes back when an app closes. Windows only. [Automatic Source Switcher](docs/USER_GUIDE.md#automatic-source-switcher)
- **Program Trigger** (filter): while a program is open, shows chosen items and switches chosen filters
  on; puts them back when it closes. Windows only. [Program Trigger](docs/USER_GUIDE.md#program-trigger)
- **Cropped View** (source): part of another source, such as your camera cropped square, as a source of
  its own. Filters on the view follow the crop, so no wrapper scene is needed. [Cropped View](docs/USER_GUIDE.md#cropped-view)

### Moving and arranging

- **Move Source** (filter): put it on your camera, once per spot. Each one is a Stream Deck key that moves
  the camera to a corner or to a spot you saved, in every scene the camera is in. [Move Source](docs/USER_GUIDE.md#move-source)
- **Move Scene Item** runs moves already saved on a scene. Use Move Source when adding a new move.
- **Match Item** (scene filter): keeps an item lined up with an item in another scene, so titles sit in
  the same place in every scene. [Match Item](docs/USER_GUIDE.md#match-item)
- **Apply Layout** (scene filter): saves an arrangement of a scene's items and glides back to it. [Apply Layout](docs/USER_GUIDE.md#apply-layout)
- **StageKit dock**: click an item into place, and make Stream Deck keys for its positions in one click. [The StageKit docks](docs/USER_GUIDE.md#the-stagekit-docks)
- **Line up, resize and snap**: from a right-click in the preview, hotkeys or the dock, measured by
  what is actually drawn in each item. [Lining up, resizing and snapping](docs/USER_GUIDE.md#lining-up-resizing-and-snapping-items)

### Transitions

- **Morph** (transition): on a change of scene, whatever is in both scenes glides from its place
  and size in the one to its place and size in the other, and the rest cross-fades. Inside a scene,
  an item hidden and another shown at the same moment change into each other the same way. [Morph](docs/USER_GUIDE.md#morph-transition)
- **Fade and Zoom** (transition): what appears grows to its size as it fades in, what disappears
  shrinks as it fades out. For a change of scene and for single items. [Fade and Zoom](docs/USER_GUIDE.md#fade-and-zoom-transition)
- **Make Room** (transition): Morph, with everything that has no partner sliding off the screen by
  the nearest edge that lies away from what morphs in. As a single item's transition, the item slides
  off (or in) away from whatever else is shown or hidden beside it. [Make Room](docs/USER_GUIDE.md#make-room-transition)
- **Show/Hide Animation** (scene filter): slides or pops an item in and out when it is shown or hidden. [Show/Hide Animation](docs/USER_GUIDE.md#showhide-animation)

### Visibility, modes and views

- **Link Visibility** (scene filter): ties eye icons together. Show only one of a set of items, show
  and hide a set together, or have a set follow one or more lead items. [Link Visibility](docs/USER_GUIDE.md#link-visibility)
- **Scene Modes** (scene filter): named modes (Game, Window, Be right back...), one on at a time, a key
  each. Turning one on shows its sources and hides the other modes'. [Scene Modes](docs/USER_GUIDE.md#scene-modes)
- **StageKit Views control panel**: keep a compact list or buttons for modes, linked visibility, Show in Scenes and saved
  views from different scenes together in one dock. Choose the buttons, labels, sections and order.
  Scene Controller holds independent groups and combined views for the panel and matching Stream Deck
  keys. [Set up the control panel](docs/USER_GUIDE.md#scene-controller-and-stagekit-views)

### Scene filters: one filter for a whole scene

- **Scene Transitions** (scene filter): one place for how every source in a scene shows and hides. [Scene Transitions](docs/USER_GUIDE.md#scene-transitions)
- **Scene Fit** (scene filter): several sources fitted into the free space together, all moving at once. [Scene Fit](docs/USER_GUIDE.md#scene-fit)
- **Scene Standby** (scene filter): every empty capture in a scene shows the standby image, set once. [Scene Standby](docs/USER_GUIDE.md#scene-standby)
- **Scene Corners** (scene filter): the same corners and edges on every source of a scene, set once. [Scene Corners](docs/USER_GUIDE.md#scene-corners)
- **Scene Shadow** (scene filter): one shadow, glow or outline for a whole scene; no source changes size. [Scene Shadow](docs/USER_GUIDE.md#scene-shadow)
- Scene Blur, and how scene filters work together: [Scene filters](docs/USER_GUIDE.md#scene-filters).

## Screenshots

These are real frames rendered by the plugin in its automated tests, using made-up sample images.

<table>
  <tr>
    <td width="50%" align="center"><b>Shadow, Glow & Outline</b><br><img src="docs/images/shadow-backdrop.png" alt="Title text with a hard shadow, a soft shadow, a rounded dark panel, and an image with rounded corners and a soft shadow"></td>
    <td width="50%" align="center"><b>Ambient Background: from image to finished backdrop</b><br><img src="docs/images/ambient-background.png" alt="Stages of the Ambient Background, from a plain image through blur, glow, mosaics and bloom to a background made from another source"></td>
  </tr>
  <tr>
    <td align="center"><b>StageKit Views: your controls in one dock</b><br><img src="docs/images/stagekit-controls.png" alt="StageKit Views buttons in Windows OBS with custom icons and a button-size control"></td>
    <td align="center"><b>Native StageKit filters in OBS</b><br><img src="docs/images/native-scene-effects.png" alt="Four native StageKit filters rendered in OBS"></td>
  </tr>
</table>

More pictures of every tool, including every blur type at three strengths, are in the [user guide](docs/USER_GUIDE.md).

## Download

StageKit is in pre-release. There is no stable release yet, so builds for Windows, macOS and Linux are on the releases page:

<p>
  <a href="https://github.com/TechSavageWorks/StageKit/releases"><b>⬇️ All releases, including pre-releases</b></a>
</p>

| File | What it is |
| --- | --- |
| `stagekit-<version>-windows-x64-Installer.exe` | Windows installer. Shows the folder it installs to and lets you change it. |
| `stagekit-<version>-windows-x64.zip` | Windows files, to copy into OBS's plugins folder yourself. |
| `stagekit-<version>-macos-universal.pkg` | macOS installer (Apple silicon and Intel). |
| `stagekit-<version>-x86_64-linux-gnu.deb` | Ubuntu 24.04 package (`-dbgsym.ddeb` holds its debug symbols). |
| `stagekit-<version>-streamdeck.streamDeckPlugin` | The StageKit Stream Deck plugin. Double-click to install. |
| `stagekit-<version>-source.tar.xz` | Source archive. |

The Windows installer shows the folder it will install to (`C:\ProgramData\obs-studio\plugins\stagekit`)
and lets you change it; OBS only loads plugins from its own plugins folder, so change it only if your
OBS uses a different one, such as a portable copy. Release notes are kept in [docs/releases](docs/releases).

## Requirements

- OBS Studio 31 or newer on Windows and macOS. Those builds are compiled against OBS 31.1.1.
- The Ubuntu package requires OBS Studio 32.2.2 or newer and uses the verified OBS 32.2.2 SDK.
- Windows x64, macOS (Apple silicon and Intel) or Ubuntu 24.04 x86_64.
- Automated tests exercise Linux OpenGL and the Windows OBS 32.2.2 frontend with software Direct3D 11.
  Those results do not establish frame times on a physical Windows GPU. macOS runtime testing remains
  unverified.
- Optional: obs-websocket (bundled with OBS) for [remote control](docs/USER_GUIDE.md#remote-control).
- Optional: Stream Deck 7.1 or later for the [StageKit Stream Deck plugin](docs/USER_GUIDE.md#stream-deck-plugin).

## Getting started

On Windows, with the installer:

1. Download the file ending in `windows-x64-Installer.exe` from the [releases page](https://github.com/TechSavageWorks/StageKit/releases).
2. Close OBS, then run the installer. Windows may warn that the publisher is unknown, because the
   installer is not signed: choose *More info*, then *Run anyway*, if you trust this download.
3. Start OBS. *Source Filter: Blur (StageKit)* and the other tools appear in the filter list of any source,
   *Ambient Background (StageKit)* in the list of sources, and the dock under *Docks → StageKit*.
   Every StageKit filter's name says where it goes: *Scene Filter: …* for a filter you add to a
   scene, *Source Filter: …* for one you add to a source. A filter you already have keeps the name
   it was given.
4. Open the [user guide](docs/USER_GUIDE.md#which-tool-for-which-job) and pick the tool for the job you want to do.

The installer puts the plugin in `C:\ProgramData\obs-studio\plugins\stagekit` and adds an entry under
*Apps & features* for removing it. It needs administrator rights for that folder.

Without the installer: unzip the `windows-x64` zip and copy its `stagekit` folder into
`C:\ProgramData\obs-studio\plugins\` yourself.

Neither route has been checked on a real Windows machine yet; please report anything that looks wrong.

## How to use

- **Lists:** wherever a StageKit filter keeps a list (sources to blur, scenes to leave a shadow off in,
  programs to capture, items to link), choose from the box to add, and press the ✕ on a row to remove that entry.
- **Filter windows:** every filter's window ends with one line that says where the filter goes and what
  switching it on does. The rest is in each control's tooltip and in the [user guide](docs/USER_GUIDE.md).
- **Scene filters** sit on a scene, not on a source, and look after the scene's sources together: add one
  from the scene's own Filters window (right-click the scene, *Filters*). [How scene filters work](docs/USER_GUIDE.md#scene-filters)
- **Which tool for which job:** a table for showing and hiding, fitting and framing, keeping items in place,
  changing the look, choosing a capture and choosing a transition is at the top of the
  [user guide](docs/USER_GUIDE.md#which-tool-for-which-job).
- **Stream Deck:** StageKit has its own Stream Deck plugin, side by side with Elgato's OBS Studio plugin.
  [Install and connect it](docs/USER_GUIDE.md#stream-deck-plugin)
- **Remote control:** with obs-websocket, send `CallVendorRequest` with `vendorName: "StageKit"`.
  [Requests and events](docs/USER_GUIDE.md#remote-control)

### Replacing other OBS plugins

In **Tools > Plugin Manager > Installed**, independently implemented components have names such as
**StageKit - Freeze Filter**; components built from an upstream plugin end in **(port)**. In a
StageKit-only collection you can disable the matching standalone plugins. Open
**Tools > StageKit > OBS filter replacements** to look up an existing filter or tool and save a converted
copy of an OBS scene collection. [Details](docs/USER_GUIDE.md#replacing-other-obs-plugins) ·
[Filter and tool equivalents](docs/obs-filter-replacements.md)

## Updates and settings

StageKit updates itself from inside OBS, on Windows.

- **It looks for a newer release** about ten seconds after OBS starts, by reading the list of
  releases of this project on GitHub. Nothing about you or your setup is sent; it is an ordinary
  web request to `api.github.com`.
- **When there is one**, a line appears at the top of the StageKit dock: *StageKit … is
  available*, with **What's new** and **Update**. With no update, the dock shows nothing of the
  updater.
- **What's new** and **Update** both list what changed since the version you have, at a glance:
  every release in between, newest first (you may have skipped a few), each with its one-line
  summary and the headlines of what it added, changed and fixed. Fifteen releases at most; the
  list then says how many earlier ones there were. *Release page* opens the full notes.
- **Update** asks first, under that list. Then the installer (and the Stream Deck plugin's file, if that plugin is
  installed) is downloaded and checked against the checksums in the release notes. If that fails it
  says so and nothing is changed. Otherwise OBS closes, Windows asks for permission to install, the
  installer runs without its pages, and OBS opens again. It will not start while you are streaming
  or recording.
- OBS's **Tools** menu has a **StageKit** entry: the version you have, *Check for updates now*,
  *Check for updates when OBS starts* and *Include test versions* (pre-releases; on, because that is all there
  is so far), and *Update to … now* while a newer version is waiting.
- On macOS and Linux it tells you about a newer release and opens its page; installing is by hand.

To update by hand instead, close OBS and run a newer installer, or replace the plugin folder with a
newer build.

<details>
<summary><b>Saving and restoring OBS's window layout</b></summary>

The same **Tools > StageKit** entry keeps **OBS's window layout**: *Save window layout* stores where every dock is,
docked or floating; *Restore window layout* brings it back; *Restore layout when a collection loads* (ticked
as it comes) does so shortly after OBS has loaded, and again after every change of scene
collection (OBS puts the docks that belong to a collection up again then), once every plugin's
docks are there; *Save it
when OBS closes* (unticked as it comes) keeps it up to date by itself, saving the moment OBS is
asked to close, before it takes its browser docks down. A layout that an earlier version saved
as OBS closed was taken after those docks had gone (the docks beside them had their room), so it
is not brought back by itself: OBS's own layout is kept until OBS next closes and saves it
afresh. Nothing happens until a layout has been saved once.
</details>

| What | Where |
| --- | --- |
| Filter, source and hotkey settings | Stored by OBS in your scene collection, alongside the filters and sources they belong to. Replacing the plugin does not change them. |
| The two update choices | Kept with the plugin, not the collection |
| Saved window layout | `window-layout.json` in the plugin's OBS config folder |
| Plugin files (Windows) | `C:\ProgramData\obs-studio\plugins\stagekit` |

## Troubleshooting

- **A StageKit filter or source shows a blank or unchanged image on Windows:** the shaders have only
  been tested with OpenGL. Open *Help → Log Files → View Current Log*, search for `stagekit`, and
  report any line that mentions an effect failing to load.
- **A filter you switched on turned itself off:** Move Source, Move Scene Item and Layout do that on purpose
  after each move.
- **Auto Capture picked up a program that is not a game:** add part of its file name to *Never capture*.
  It does not pick up a game: add part of its file name to *Always capture*.
- **Auto Capture is aimed at a game but the capture stays empty:** with an NVIDIA card, set
  **Vulkan/OpenGL present method** to **Prefer native**. [Why, and more fixes](docs/USER_GUIDE.md#troubleshooting)
- **Items inside a group are missing from a scene filter's item list:** add the filter to the group itself instead.
- **OBS froze while sources were shown and hidden with Morph or Make Room:** update StageKit (fixed after
  beta198). [What to send if it still happens](docs/USER_GUIDE.md#troubleshooting)
- **OBS's *Average time to render frame* went up:** send the OBS log, which has StageKit's own timing lines.
  [Reading the timing lines](docs/USER_GUIDE.md#troubleshooting)

## Development

Start with [AGENTS.md](AGENTS.md), then [DEVELOPMENT_HANDOFF.md](DEVELOPMENT_HANDOFF.md).

Build and run every test on Linux:

```bash
tests/run-tests.sh
```

Before pushing, the template's CI requires:

```bash
clang-format --dry-run --Werror $(git ls-files 'src/*.cpp' 'src/*.hpp' 'tests/*.cpp')
gersemi --check CMakeLists.txt tests/CMakeLists.txt
bash scripts/check-root.sh
python3 scripts/check-guide-settings.py
```

The Stream Deck plugin's code is in [`streamdeck/`](streamdeck):

```bash
cd streamdeck && npm install && npm run build && npm test
```

Windows and macOS builds come from GitHub Actions, based on the official
[obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate).

<details>
<summary><b>Collection merge scripts</b></summary>

`scripts/merge-capture-scenes.py` turns a collection with a scene per capture into one with two
layout scenes, *Live* and *Chat Live*, added beside the old ones,
`scripts/merge-holding-scenes.py` adds one holding scene, *Standby*, beside Stream Start, Be Right Back, Intermission and Stream Ending (and brings a holding
scene it made before up to date), and `scripts/merge-columns.py` gives the Chat Live scene
a second column (the GBA windows of Dolphin-GBA-Scene) beside the chat column, each for a
side-by-side trial (see the scripts' headers). Each switch they make has *Switch to scene* set:
the captures' to Live, the titles' to Standby, the column markers' to Chat Live. Each reads one
file and writes another, with a report. A collection merged before 0.1.0-beta154 (scenes called
Full-Capture-Scene, Component-Capture-Scene, Holding-Scene) is refused: merge again from the file
before it.
</details>

<details>
<summary><b>Measuring performance</b></summary>

<!-- ==== scene-filters:perf (Measuring) ==== -->
`tests/run-perf.sh <build dir>` measures what StageKit's filters cost a frame, headless
(`tests/collection-perf`, built with the tests): it writes a synthetic collection of the shape of a
large StageKit setup (`tests/make-perf-collection.py`, nobody's own sources), shows each of its
layout scenes and then none, and prints each StageKit kind's instances, microseconds a frame and its
per-call mean, p50, p95 and longest, beside OBS's own `tick_sources` (`tests/perf-compare.py` puts
two runs side by side). `PLUGIN=<other stagekit.so>` measures another build the same way. It is not
part of `run-tests.sh`, and its times are llvmpipe's: compare runs with each other, not with a real
OBS.

For a matched performance comparison, run `bash tests/check-render-performance.sh build-ports`
after building the native tests. It builds the frozen beta250 plugin, then uses the candidate
harness for both plugins in baseline/candidate/candidate/baseline order. The large Scene Fit
collection and a focused Scene Shadow plus Scene Blur scene use the same automatically selected
canvas scale, six seconds of warmup and 450 measured frames per trial. Results, complete logs,
commit identities and renderer details are saved under `build-ports/performance-results` and
uploaded by the native CI check. The summaries separate whole OBS frame, render and tick
distributions from per-filter inclusive times. Missing or incomplete measurements fail the
check; timing variation on a shared software renderer does not establish a hardware speedup.

The Windows portable OBS check also records quiet normal-rendering measurements with prepared
shadow reuse and its original preparation path in the same build. It saves OBS's average frame
time, completed frames and graphics-adapter logs. Its timed intervals exclude screenshots and
manual fixture renders. These diagnostics identify the tested backend and do not establish a
speedup on another Windows GPU.
<!-- ==== end scene-filters:perf (Measuring) ==== -->
</details>

## License

[GPL-2.0](LICENSE), the same license as OBS Studio.
