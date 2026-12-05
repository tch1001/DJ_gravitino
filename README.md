# Gravitino DJ

Open-source DJ software for people who'd rather perform than rehearse.

Gravitino's core idea: **record a transition once, replay it forever**. Nail the
blend between two songs one time — every fader move, EQ sweep, and tempo nudge is
captured as a portable *transition file* (`.transition`, human-readable YAML). Next time
you load that pair of tracks, pick the recorded transition and Gravitino performs
it beat-perfectly, or teaches it to you hands-on in Tutorial mode. Transitions
are plain text: diff them, edit them, share them.

## Status

MVP targeting macOS (Apple Silicon), built with Qt 6 for eventual
cross-platform support. Local MP3, FLAC, WAV, and AIFF playback. First-class hardware support
for the Pioneer DDJ-FLX4 controller.

## Features (MVP)

- Two decks with waveform display, play/cue/hot cues, tempo slider with beat
  sync; PLAY while holding CUE or a hot cue latches the preview into continuous
  playback
- Selectable CoreAudio output for MacBook, Bluetooth, or DDJ-FLX4 speakers.
  With Mac/Bluetooth master output, a second FLX4 stream still carries
  pre-fader headphone cue; selecting FLX4 routes master 1/2 + phones 3/4
- Mixer: channel faders, 3-band EQ, trim, optional crossfader (OFF by default)
- Automatic BPM detection and beatgrid
- Library browser scanning local MP3, FLAC, WAV, and AIFF files (tags via TagLib)
- **Replacement-audio alignment** — right-click a song → Align replacement
  audio, or a portable transition → Align replacement audio → Outgoing/Incoming.
  Match a musical point on two zoomable waveforms, audition A/B, or use the
  transition's start as the reference. Saves a local binding and transfers the
  original grid to the new encode; original audio, cues and recipes stay intact.
  Keep both files and confirm the music stays aligned across the transition
  sections. Different intro/outro lengths are fine when the needed audio fits;
  a missing section reports the affected transition. Choose the new asset on load.
- **Default transition audio** — right-click a transition → Default audio… to
  choose preferred outgoing/incoming files locally. Confirmed alternate versions
  receive the same playing-FROM suggestions. Defaults follow folder moves and
  never replace a compatible song already playing; choose Ask to clear them.
- **Transition recording & replay** — the headline feature (see
  [docs/TRANSITION_FORMAT.md](docs/TRANSITION_FORMAT.md))
- **Visual transition authoring** — create or edit an edge on synchronized
  outgoing/incoming waveforms, drag actions and automation at fractional beats,
  manage temporary cues/loops and initial state, audition from any cursor, and
  write mouse automation without touching the live decks
- **Offline set recording** — queue connected transitions, choose compatible
  audio files, and export a continuous WAV faster than realtime, with embedded
  transition recipes and chapter markers
- Full virtual DDJ-FLX4 Tutorial overlay: highlights each recorded gesture,
  accepts clicks or physical input, checks referenced hot-cue assignments,
  and shows live green targets on the real deck/mixer controls
- DDJ-FLX4 plug-and-play MIDI mapping with LED feedback (hot-plug supported —
  plug it in any time)
- Live hardware/software sync status with optional cyan physical-position
  ghosts, absolute-control freezing, and jump-free per-control pickup;
  hardware actions stay disabled until a controller is connected

## Build

```sh
brew install qt rtmidi taglib libyaml cmake ninja
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/gravitino            # launch the app
./build/gravitino --selftest # headless: renders a scripted transition to WAV
./build/gravitino --convert-transitions # copy legacy .gvt files to YAML
```

## Using it

1. Launch `./build/gravitino` — it scans `~/Music` (File ▸ Open Music Folder to
   change) and analyzes BPM/beatgrids in the background.
2. Load a track on each deck (Load ▶ A / Load ▶ B or double-click), press PLAY.
   Without a controller, drag a mapped HOT CUE pad onto PLAY and release to
   latch it exactly like holding the pad while pressing PLAY on hardware. Drag
   either deck's rotating platter diagonally: bottom-left moves forward and
   top-right moves backward at 0.2 ms per projected pixel. It shifts the
   playhead without interrupting playback (and leaves a paused deck paused).
   The counter below the disc shows the canonical fractional beat used by
   `.transition` files.
   Keyboard: **W/E/R** = left-deck back 8 beats / play-pause / forward 8 beats;
   **U/I/O** does the same on the right. Pads 1–8 use `ASDFZXCV`
   on the left and `JKL;M,./` on the right (the final key is slash).
   Pad keys follow the selected bank, including normal or transition CUSTOM.
   In HOT CUE mode, **Shift + a pad key** removes that song hot cue; temporary
   transition cues and other pad banks are protected.
   Hold a cue to preview, release to return, or press **E/I** while holding it
   to keep playing. These follow the visible Live/Preparation workspace, ignore
   held-key repeats, and do not intercept typing, dialogs, or editor audition.
   Press **Escape** or click outside the library search to return to deck
   hotkeys without clearing your search.
3. **Record a transition**: with the outgoing deck playing, hit ● REC, do your
   blend (channel faders, EQ, sync, hot cues — mouse or FLX4), then
   ■ STOP & SAVE and name it. It lands in `~/Music/Gravitino/Transitions/` as
   a readable `.transition` YAML file you can edit in-app or share. Existing
   `.gvt` files remain readable and are never overwritten during conversion.
   The crossfader is disabled on launch; uncheck **OFF** beside it to enable
   manual use from center. Hardware must pick up center before taking over.
   It is deliberately excluded from transition recording and playback.
4. **Replay it**: next time that pair is loaded (matched by confirmed binding,
   structural fingerprint, or a checked recording ID), it appears in the Transitions list —
   ▶ PERFORM executes it beat-perfectly at whatever tempo you're running. If
   the transition uses stems that are not ready, the setup row warns you and
   offers **PREPARE STEMS** before Perform or Prime can start. Use **Graph…**
   beside New to open the separate force-directed library graph; hover any song
   to highlight its longest feasible route and estimated time to the end.
   The Library sidebar's **Undone** smart folder shows analyzed songs with no
   incoming or outgoing transition, so gaps in a planned set are easy to find.
   With **Recommended** enabled, playing a song groups the library into exact
   Camelot-key + nearby-BPM matches, nearby-BPM matches, and the remaining
   tracks, with subtle separators between groups.
5. **Learn it**: 🎓 TUTORIAL opens a full virtual FLX4, lights each move up to
   eight beats ahead, and scores physical-controller or virtual-control input. It
   warns before starting when an action lacks an FLX4 mapping or a referenced
   hot cue is missing, unverifiable, or mapped to the wrong beat. Human mode's
   **SHOW CUES** checkbox is on by default and marks every condensed action on
   both the overview and zoomed waveform views. PRIME's amber markers show the
   exact preflight target; green markers then follow the authored state and
   ramps live throughout Tutorial.
6. **Author it on the computer**: open Library > Transitions and choose New or
   Edit. The dedicated editor has beat-grid snapping (Option bypasses it),
   exact property tables, undo/redo, a private MASTER preview, stem preparation,
   automation writing, and crash-recovery drafts. Legacy or endpoint-changing
   edits are always saved as a new `.transition`.
   Use **OUT / SAMPLE — Choose…** or **IN — Choose…** above the timeline to
   select compatible audio for this editor without rewriting the recipe or
   library defaults. Choose **Different song / new entry** to reuse the same
   action sequence as a separate variant: set the new song's entry beat, then
   refine its cues/loops and audition. Action times and tone-note rhythms stay
   unchanged; source positions shift together and tempo ratios retain playback
   BPM. Tone play samples the selected outgoing song. Review the slice and
   musical phrasing before saving; this does not make different songs equivalent.
7. **Record a whole set**: choose **Live queue / Record set…** in the transition
   library. Check transitions and add them to the
   ordered queue, or paste one song per line into **From song list…**. Missing
   or ambiguous edges, incompatible audio, missing stems and already-passed
   entry points are reported before export. Use **Audio files…** when several
   encodes match. Save/open the queue as a local `.set.json` file.
   BPM and LOW/MID/HIGH EQ knob positions change linearly in elapsed time over
   each solo section to match the next transition's setup; authored transition
   automation is retained. The first song
   starts at its beginning and the last plays to its end. Key lock defaults on.
   Export is isolated from live decks and writes a new 48 kHz stereo 16-bit WAV
   with recipes, exact transition timing and BPM/EQ ramps embedded in a `gvtm`
   JSON chunk, plus ordinary title/chapter tags. Source transitions, beatgrids
   and permanent cues are never edited. Standard WAV's 4 GiB limit applies.
8. **Plan a branching set**: click **Set planner…** beside Live queue / Record
   set (also under the Transitions menu). Double-click available transitions
   to build a graph, drag songs to arrange it, and select edges to label them
   or **Make default / arm**. The highlighted route follows one default edge
   per song and plays hands-off; accidental cycles are rejected. Save/Open
   uses a separate local `.setplan.json`, containing layout, labels, defaults
   and recipe references—not copies or edits of your transitions. You can
   import an acyclic linear `.set.json` and send a graph's default route to
   the queue for WAV export.
   **Play default route** uses the same protected live decks as Live Queue.
   Choose a separate preparation output for headphones; preparation controls
   stay independent of the audience's music. Add newly saved transitions or
   arm a different future branch while playing, including extending the final
   song. Completed/playing edges stay locked; already-passed or incompatible
   entries are refused without restarting audio. Moving nodes and editing
   labels never reloads playback. Closing the planner leaves music running.
   See [SET_PLANNER.md](docs/SET_PLANNER.md) for the workflow and safety limits.

The set tool also runs independently without opening an audio device:

```sh
./build/gravitino --set-builder                     # separate GUI
./build/gravitino --set-builder my-set.set.json     # reopen a saved queue
./build/gravitino --check-set my-set.set.json       # read-only preflight
./build/gravitino --render-set my-set.set.json --output new-set.wav
```

The WAV plays normally in ordinary players; applications that strip unknown
chunks can remove its embedded recipes. Automatic library import of recipes
from a WAV is not part of this tool. The live REC MASTER path is unchanged;
it currently writes PCM WAV without this new set manifest.

`--selftest` writes `selftest_out.wav` in the working directory; its temporary
transition round-trip files are removed automatically.

Plug in a DDJ-FLX4 at any time — the status bar shows the connection and all
controls + LEDs map automatically (see docs/STATUS.md for the exact mapping).
Unplugged audio outputs reconnect automatically without resetting the decks.
An explicitly selected headphone device stays silent while unplugged (no
unexpected fallback to speakers); **System Default** follows macOS routing.

Choose the master speakers under Settings ▸ Audio Output. The system default is
used initially; Bluetooth works with its expected latency, while a connected
FLX4 continues to provide the separate headphone-cue output.

Utility/dev flags: `--convert-transitions` (idempotently create portable copies
of every legacy transition), `--selftest` (headless render check), and
`--autoload [A B]` (auto-load matching library tracks onto the decks).

## Repository layout

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Agent/contributor handoff
notes live in [docs/STATUS.md](docs/STATUS.md).

## License

GPL-3.0 (DJ ecosystem heritage: Mixxx is GPL).
