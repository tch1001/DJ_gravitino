# Set Planner

Open **Library → Transitions → Set planner…**, next to **Live queue / Record
set…**, or use **Transitions → Set Planner…**. This is a separate editable
graph, not the existing library-wide Graph explorer.

## Build and save

1. Search the available transitions and double-click to add an edge. Songs with
   matching known identities join into one node. The first outgoing edge is that
   song's default. Legacy `.gvt` recipes are hidden unless explicitly enabled.
2. Add more edges to make forks. Select an edge and click **Make default / arm**
   to choose that fork. The lime route is the complete hands-off path from
   **Start song**; solid edges are defaults, dashed edges are alternatives.
3. Select an edge to give it an optional plan-only label. Drag song nodes, use
   **Auto arrange**, **Fit graph**, the zoom slider or Command/Ctrl+wheel.
4. Select a song and **Choose audio…** if multiple compatible local files exist.
   The chosen file must work for every connected transition. This does not
   align a different arrangement; use the existing alignment tool first.
5. Save as `.setplan.json`. Graph saves never edit transition recipes, audio,
   grids, permanent hot cues or catalog defaults. **Import linear set…** creates
   a graph from an existing `.set.json`; sets that revisit a song create a cycle
   and are refused. **Queue / Record route…** exports the default path through
   the existing set recorder.

Disconnected branches can remain in the graph, but only the highlighted route
plays. Acyclic does not necessarily mean playable: preflight also checks missing
audio/stems and whether each transition's entry can follow the preceding exit.
The planner rejects incompatible joins instead of silently fading/restarting a
song. Cycle rejection leaves the entire prior graph unchanged.

## Play and adapt to requests

Choose the headphone device under **Preparation output**, then **Play default
route**. The existing independent live decks own MASTER. **Preparation decks**
and **Live decks** choose which workspace your controls target. Preparation
sharing MASTER is explicitly warned about; unavailable preparation output stays
muted. Use a separate output to audition without affecting the audience.

Select any song node and use **Play from here** to start at that song's beginning
and follow its default branches. **Fade in from here** starts the same route
with an output fade; the seconds control sets the duration (3 seconds by
default). A final or isolated song can play on its own. These starts do not
change the saved **Start song** or mark the graph dirty. Live branch edits and
the highlighted path follow the chosen start for that session.

**Play silently from here** starts the selected song with its channel fader at
zero and opens **Live queue decks**. Seek or beat-jump to the part you want,
then raise that channel fader yourself. Automatic transitions wait while the
starting fader is closed. Raising it after an entry has passed does not trigger
that skipped transition; rewinding and crossing the entry again still works.
Headphone CUE remains available before opening the fader.

Use **Fade out** to bring the current route to silence and stop, then select
another node and start it normally or with a fade-in. Fade out and fade in are
separate actions. A paused route stops immediately because it is already
silent. Musical route edits wait until the fade-out finishes; labels and layout
remain editable. Fades affect live output without rewriting channel faders or
transition automation.

You can prepare a new transition in the ordinary editor while the set plays.
After saving it, it appears in the planner's available list. Add it, select its
edge and **Make default / arm** before its entry passes. Extending a final song
uses the same mechanism. No transition fires just because you select its edge.

Completed and currently executing edges are locked. A late branch or unsafe
audio replacement fails without changing live playback; choose a later entry.
Layout and labels can be changed at any time without decoding/repriming audio.
Opening a different plan requires stopping live playback first. Changing the
ordinary live queue or manually taking over live decks detaches the graph; its
subsequent edits are offline until you explicitly stop and restart from it.

**Pause live** keeps position. **Stop…** stops the music after confirmation but
retains protected routing. **Return to ordinary mixing…** releases that routing
only after preparation/editor audition is stopped. Closing this window never
stops playback; the main window's live controls remain available.

## File and compatibility notes

The JSON document has `format: "gravitino.set-plan"`, integer `version: 1`, a
plan ID/title, `start_node`, `key_lock`, `nodes` and `edges`. Each song node has
an ID/title, recording-identity aliases, x/y position, `default_edge` and an
optional `asset_path`. Each edge has an ID, `from`/`to` node IDs, `transition_id`,
`transition_path` and optional `label`.

Paths are local, not an embedded music bundle. Relative paths in imported plans
are resolved against the plan file's directory. Recipes renamed in the library
can resolve by unique transition ID; missing/ambiguous recipes and changed
endpoints require explicit repair. Saved plans do not snapshot recipe contents:
opening/starting uses the current validated library recipes, while a running
route keeps its accepted snapshots. Source changes during playback are not
silently adopted. Plans allow 256 songs, 1024 edges and 200 transitions on the
playing path, with a 2 MiB file limit.
