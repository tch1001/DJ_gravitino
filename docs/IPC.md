# Local app control and diagnostics

The desktop app starts a local JSON-RPC server automatically. Prefer this
interface over macOS accessibility for inspecting playback, saving the planner,
reproducing control sequences, and collecting evidence when something goes wrong.
Commands operate on the running app, including an open, unsaved play order.

## Command-line client

From the repository root, with Gravitino running:

```sh
python3 tools/gravitinoctl.py ping
python3 tools/gravitinoctl.py help
python3 tools/gravitinoctl.py state
python3 tools/gravitinoctl.py queue.get
python3 tools/gravitinoctl.py queue.save '{"path":"/tmp/my-set.json"}'
python3 tools/gravitinoctl.py diagnostics.save '{"path":"/tmp/problem-report.json"}'
```

Use a fresh report filename each time. Saves require absolute `.json` paths and
an existing parent directory. `queue.save` refuses an existing file unless
`"overwrite":true` is supplied; `diagnostics.save` always creates a new file.
Set files use the same `gravitino.set` format as the planner's Save set action.
Saving does not interrupt playback or require opening the planner.

The client uses only Python's standard library. JSON parameters can also come
from stdin by using `-` as the second argument. It prints the result as JSON,
returns 0 on success, 1 for an app error, and 2 for a transport/input error.
`--timeout` controls the client timeout in seconds (default 10).

## Inspect a reported playback problem

Capture a report while the issue is happening, before stopping or restarting:

```sh
python3 tools/gravitinoctl.py diagnostics.save '{"path":"/tmp/gravitino-issue-1.json"}'
python3 tools/gravitinoctl.py events.get '{"after":0,"limit":1000}'
```

Reports contain current deck/queue state and the last 1,000 diagnostic events.
Events include UTC timestamps and increasing sequence numbers. Follow the
`next_cursor` with another `events.get` request; `truncated:true` means older
events have fallen out of the ring. History starts when IPC starts and is not
persisted across restarts. Reports include local paths and song metadata, but
no audio samples. They are saved locally and never uploaded by the app.

`state` exposes both independent workspaces, track identities and effective
grids, playback positions, mixer/stem/FX values, live phase and transition beat,
entry enabled/crossed state, incoming decode readiness, routing (including
`preparation_shared_with_master` for explicitly shared main/preparation output), MIDI connection
and pending pickup count, and master/transition recording state.

Live events capture the actual song paths/titles, queued transition identity,
entry position, trigger state and fade reason at the time of the event.
`fade_reason` is the most recently selected reason: `planned_join`,
`entry_already_passed`, or `outgoing_song_changed`. It can remain populated
through that restart, so use phase and event type to determine when it happened.
`entry_crossed` is emitted before launching the transition clears the latch.
Explicit starts have a separate `entry_explicit_start` event. Decode requests,
completion/discard, manual takeover, pause/resume, transition start/end, queue
completion and errors are recorded. Human UI/MIDI controls and IPC commands are
recorded; high-frequency replay/automation controls are excluded.

`queue.get` includes the saved document, zero-based rows, resolved assets and
entry/exit timing, validation errors/warnings, and fade boundaries.
`planned_fade` is the static planner decision; `live_fade` also reflects live
decisions and previously performed fades while live routing is retained.
A fade marker belongs **before** that row's outgoing song, between the previous
row and this one. The planner's readiness covers the whole set; starting at a
later row validates the remaining suffix through the usual live queue rules.

## Commands

| Method | Parameters / behavior |
| --- | --- |
| `ping`, `help` | Identity/protocol version; available methods and control ranges. |
| `state`, `queue.get` | Read the running state and planner. |
| `queue.save` | `path`, optional `overwrite` (default false). |
| `queue.load` | `path`; load a saved set using the planner's existing format. |
| `queue.set` | `transition_paths` (absolute saved recipe paths, maximum 200), optional `title`, `key_lock`; replace/reorder the planner. An empty list clears a stopped planner. |
| `live.start` | `row` (default 0), `mode`: `song` (outgoing song), `incoming` (incoming song), or `transition`. Requires a stopped queue. |
| `live.pause` | Required boolean `paused`. |
| `live.stop` | Stop the live decks and retain isolated preparation routing. |
| `live.take_control` | Manual takeover; retains a compatible pending transition trigger. |
| `live.leave` | Release live routing; requires stopped live and preparation playback and no editor preview. |
| `workspace.select` | `workspace`: `live` or `preparation`; changes visible decks and MIDI target. |
| `deck.control` | Required `workspace`, `deck` (0 = A, 1 = B), `control`, `value`. |
| `transitions.list` | Optional `query`, `offset` (default 0), `limit` (default 100, maximum 200). |
| `transition.get` | `id` from `transitions.list`; saved recipe metadata and YAML. |
| `library.list` | Optional `query`, `offset`, `limit` as above; effective grids and analysis readiness/errors. |
| `events.get` | Optional `after` sequence (default 0), `limit` (default 100, maximum 1000). |
| `diagnostics.save` | `path`; save state, queue and recent events. |
| `app.quit` | Optional booleans `stop_playback` and `stop_recording` (both default false). |

Queue updates preserve the existing protections for completed/in-flight entries
and playing assets. Exporting blocks queue edits and live start. IPC changes
flow through the same planner/session code as the UI. `deck.control` dispatches
through the selected workspace's ControlBus as a UI-origin action, including
normal live takeover and recording behavior. Preparation controls are rejected
while the editor owns its preview output.

Deck controls: `play`, `stop`, `loop_exit`, `beat_sync` use value 1 for a press.
`beat_sync` matches the other deck's current BPM and beat phase in the requested
workspace. `fader`,
`trim`, `eq_low`, `eq_mid`, `eq_high`, `filter`, `stem_vocals`, `stem_melody`,
`stem_bass`, `stem_drums`, `fx_on`, `fx_wet` accept 0–1. EQ/filter value 0.5 is
neutral. `tempo` accepts a playback ratio of 0.5–1.5; `beat_jump` accepts signed
beats from −64 to 64. `play` starts a deck; `stop` pauses its transport at the
current position. Use `live.pause` to pause/resume the whole live workspace.

```sh
python3 tools/gravitinoctl.py live.start '{"row":3,"mode":"transition"}'
python3 tools/gravitinoctl.py live.pause '{"paused":true}'
python3 tools/gravitinoctl.py deck.control '{"workspace":"live","deck":0,"control":"fader","value":0.5}'
python3 tools/gravitinoctl.py app.quit '{"stop_playback":true,"stop_recording":true}'
```

Quit acknowledges before scheduling shutdown. It refuses to quit during an
export, transition recording, or while the transition editor is visible, to
avoid losing edits. An unsaved Set Planner graph also prevents IPC quit (save
it first, or quit interactively and answer its save prompt). Active playback and master recording require their explicit
stop flags. Quit does not save the planner automatically. There are no recipe,
grid, permanent cue/loop editing, file deletion, or arbitrary code commands.

## Transport and access

- Default socket: `~/.gravitino/ipc/control.sock`. This is a Unix-domain socket,
  with access limited to the current macOS user; there is no network listener.
- `GRAVITINO_IPC_SOCKET` overrides the path for app and client; the client also
  accepts `--socket`. Use an absolute path of at most 100 UTF-8 bytes in a private
  directory owned by the user, mode 0700. Missing directories are created.
- Launch with `--no-ipc` to disable. Failure to bind logs a warning and leaves
  the app usable. An active server is never replaced; owned stale sockets can
  be reclaimed after a crash. Regular files/symlinks are not replaced.
- Each connection sends one UTF-8 JSON object followed by newline, and receives
  one newline-terminated response. Reconnect for the next request. Example:
  `{"jsonrpc":"2.0","id":1,"method":"state","params":{}}`.
- `id` is required (string, number, or null); `params` must be an object.
  Notifications, batches and pipelining are not supported. Responses use the
  matching `id` and either `result` or `error` with numeric `code` and `message`.
- Limits: 1 MiB request, 8 MiB response, 8 active connections, 10-second connection
  deadline. Use pagination for library/transition/event lists.
- Errors: −32700 invalid JSON, −32600 invalid request, −32601 unknown method,
  −32602 invalid parameters, −32603 unexpected handler error, −32000 app/state
  rejection. Retrying a timed-out mutation can repeat it; inspect state first.

`LocalServer` and `AppControl` run on the GUI thread. No socket processing or
JSON serialization runs on the audio callback. Playback state snapshots read
existing atomics; they are diagnostic observations, not sample-atomic captures.

Tests: `test_local_ipc` checks framing, limits, permissions, stale/colliding
sockets and the Python client. `test_app_ipc` exercises real MainWindow/planner
objects with isolated synthetic audio, including saving during live playback,
protected queue edits, independent controls, a passed-entry fade report and
shutdown guards. Both are included in the normal ctest suite.
