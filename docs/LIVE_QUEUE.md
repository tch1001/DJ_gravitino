# Live queue and preparation decks

1. Open **Transitions → Live Queue / Record Set**, or **Play order…** in the
   main window. Double-click a transition to add it, or drag it into Play Order.
   Drag Play Order rows to rearrange them. Adding a transition clears the
   search and scrolls to the next-song suggestions.
2. Select X→Y to see Y→* suggestions first, followed by *→Y, then unrelated
   transitions. To swap an upcoming
   transition, select its replacement in the available list, then right-click
   the Play Order entry and choose **Replace with selected available transition**.
3. Click **Play from selected song**, or right-click an entry to start from
   either song or directly at its transition. Automatic playback performs the
   saved transitions and continues through the set. A faint red line marks
   joins that fade the previous song out completely before fading the next in.
4. Use the main **Live queue decks / Preparation decks** selector. Each workspace
   keeps its own loaded tracks, positions, mixer and transport. Controller
   controls follow the selected workspace, with pickup for absolute controls.
5. The main status shows the live song(s). **Take control**, live deck controls,
   or loading a replacement onto a stopped live deck hands the set to the DJ.
   The queued transition stays armed while you adjust the mixer or transport
   with its songs loaded. It fires on a forward playback crossing of its start:
   seeking past it does not fire it. Lower the fader, rewind before the orange
   marker, then play across it to perform (or retry) that transition and resume
   the automatic queue. Loading a different song cancels that pending trigger.
   Use the planner to start again from any other desired entry.
   Upcoming transitions remain editable during automatic playback.
   The live deck overview and detailed waveforms show the transition start,
   human action cues and saved annotations, with a beat countdown above them.
6. Choose **Preparation output** in Settings or the planner for auditioning.
   It can be a separate audio device, FLX4 headphones, or muted. Headphones
   are not required to start the queue.

Songs needing stems are highlighted; **Prepare missing stems** appears with
that warning. Starting later in a set does not require stems for skipped songs.
For transition editing, already cached required stems load automatically.

The main **Pause** and **Stop** controls affect the live program. Closing the
planner leaves it running. After stopping, **Return decks to MASTER** restores
ordinary preparation-deck playback on the main output; stop those decks and the
editor preview before returning.

Live playback uses controllable decks, not a long prerendered audio buffer.
Upcoming audio is decoded in the background. A late decode waits at the
transition entry. Test physical audio/controller routing before relying on
this release for a gig; automated checks cannot verify a particular hardware
setup or hours of real-world playback.
