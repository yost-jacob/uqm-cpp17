# Common mode runtime — reference interface

**Proposal, not production code.** [interfaces.hpp](interfaces.hpp) is a
standalone C++17 declaration sketch. Nothing here is linked into the game.
It establishes responsibilities and lifetime contracts before we replace the
existing loops. It does not implement another graph engine, compositor or SDL
adapter. See the [requirements audit](../runtime-requirements.md) for the complete
capability inventory and the [ownership checkpoint](../modes/ownership-roadmap.md)
for what the running game already owns.

## Composition

```text
Application / UQM_Context
  device services + mutable GameConfiguration
    Session
      asset cache + persistent state + dispatcher
        GameMode
          ModeRuntime<Simulation, UI, AVCompositor>
            simulation: transient objects, rules or graph cursor
            UI: layout, panes, focus, menus and input routing
            compositor: layered scene, animation players and local audio mix
```

Each mode owns its runtime as a member. The runtime owns its three concrete
components by value. They borrow device services and session assets; simulations
also receive exactly the session state they need through their constructors.
A title simulation does not receive a campaign it does not need. Queries take
const state references; explicit actions receive mutable access to the relevant
story/inventory/configuration interface. Shared galaxy ownership remains a
session concern, not a compositor or runtime policy.

`Simulation`, `UI`, `Presentation` and `Runtime` are conventional virtual
interfaces. `ModeRuntime` selects their concrete implementations through template
parameters; `AVCompositor` is the default final parameter. There is no requirement
to make every method in every concrete component virtual. The movable concrete
policies can be constructed with their own ordinary, explicit constructor
arguments, then moved once into the composition. No variadic constructor or
registry is needed. Moves transfer ownership; they do not deep-copy graphs or
media. Copying the runtime is disabled.

The reference uses `DeviceServices` for the future facilities of UQM_Context.
It is not a second production context. Likewise its `AssetCache` and
`GameConfiguration` names stand for the existing session/application facilities.
Production adapters will use those existing types. Renderer/audio representation
and backend library selection remain open; no SDL types cross these interfaces.
The empty AudioDevice interface is an intentional backend boundary placeholder,
not an implementable mixer API.

## Responsibilities and communication

| Participant | Owns / decides | Calls |
| --- | --- | --- |
| Mode | Runtime lifetime, host frame loop, child handoff, result translation | initialize / advance / frame / suspend / resume |
| Runtime | Frame ordering, clock advancement, event delivery and terminal result | UI, simulation and compositor directly |
| Simulation | Objects and behavior, graph cursor/local variables, explicit state actions | UI requests and Presentation requests |
| UI | Menu definitions in use, panes, resolution layout, focus and cursor | Presentation requests; returns typed UI events |
| AV compositor | Animation cursors, layers, playback instances, audio mix and synchronization | Device services; returns typed playback events |
| Device services | Actual rendering, audio output and input collection | Never call graph/story actions from device callbacks |

Requests are ordinary function calls, such as `ui.showChoices(menu)` and
`presentation.play(sequence)`. The recipient copies anything it retains or owns
an asset lease. A borrowed request object never escapes the call.

Results are finite typed variants, not a general event bus. UI reports choices;
presentation reports playback completion and named cues. Only the runtime drains
and delivers events on the gameplay thread. The simulation decides whether a
cue changes a story flag, advances a graph or does nothing. Rendering and audio
do not own callable story hooks. Unknown script verbs/handlers continue to fail
at graph loading, as agreed for conversations.

`UserInterface` is the narrow interface offered to simulations. They request
choices or a layout without knowing how input is mapped or panes are arranged.
`UI` adds those runtime-facing operations. This separates requests from UI
implementation details without requiring another owning object.

## One frame

The mode polls input and obtains a steady-clock delta. Runtime advancement then:

1. Rejects advance before initialization, during suspension, or after a result.
   A terminal result can be read again without executing another frame.
2. Applies a resize through UI, then routes input through UI once. Handled input
   is removed before the remaining snapshot reaches the simulation. Global quit
   takes priority; a focused widget cannot consume the application quit request.
3. Delivers ordered UI events to the simulation, stopping at a terminal result.
4. Chooses simulation delta from UI's pause policy. Local pause supplies zero;
   presentation still receives elapsed time. Input/events remain deliverable so
   pause menus and graph choices can close themselves.
5. Advances the simulation, then UI presentation, then the compositor. Checks for
   completion between stages. Physical simulations can subdivide their delta
   into fixed ticks; the common runtime does not impose one physics timestep.
6. Drains presentation events, delivering each at most once. An event generated
   while processing this batch waits until the next frame; no recursive drain.
7. If still running, the mode submits `runtime.frame()` to the renderer. Its
   borrow ends at the next runtime mutation; an asynchronous renderer retains
   its own leases for queued work.

This is intended ordering, not an implemented loop in this reference. Once a
result exists, no later queued event may mutate story/inventory or trigger a
successor. Decisions and action nodes can advance synchronously inside the graph
executor, using its existing cycle/step budget; the frame loop does not spin on
unbounded silent script nodes.

## Time, audio and cancellation

There are two different pauses:

- **Local UI pause:** simulation delta is zero. UI animations and the allowed
  audio/ambient presentation keep advancing. Mode-specific UI decides whether
  opening a menu pauses its simulation; campaign time policy is not global.
- **Child-mode suspension:** both parent clocks stop, parent playback pauses and
  device/input focus is relinquished. Child teardown occurs before parent
  resume. Resume rebases host timing, reacquires services and redraws retained
  state; it never catches up time spent in the child or replays initialization.

A positive simulation delta denotes time to advance, not an absolute timestamp.
Elapsed durations must be nonnegative. Backend suspension/clock rebasing prevents
an arbitrarily large catch-up frame after returning from a child.

Playback tokens distinguish repeated uses of the same asset. Cancellation,
skipping, failure and natural completion have distinct terminal reasons. Stop
is idempotent for an already-ended token. The compositor emits at most one
terminal event for a token, and rejects events from retired backend playback
instances. When a script changes its wait target, it ignores terminal events for
the old token. Destruction disconnects callbacks, stops local playback and
releases leases; it never delivers pending gameplay actions.

For speech/lip synchronization, the animation follows observed audio position,
not an estimate from elapsed ticks. Seeking, skipping, dropped render frames and
underruns must keep that same clock relationship. Music can continue while a
slide changes because it is an independent playback instance. A clip can also
carry named timed cues, but only the simulation interprets them as script events.

## Title frontend example

```cpp
using TitleRuntime = ModeRuntime<
    GraphSimulation<TitleScript>,
    TitleUI,
    AVCompositor>;
```

The graph container remains a replaceable parameter inside GraphSimulation.
Loading JSON or building a small graph directly in C++ produces the same validated
runtime graph. The simulation owns both the graph and its presentation script;
the compositor receives playback/scene requests, not dialogue nodes.

```text
Start music
  -> show first slide
  -> wait for its cue / duration
  -> show next slide ...
  -> use title layout
  -> offer New Game / Load / Melee / Settings / Credits / Quit
       New Game -> StartCampaign
       Load     -> pick slot -> LoadCampaign(slot)
       Melee    -> StartArcade
       Settings -> settings activity -> return to title choices
       Credits  -> credits sequence  -> return to title choices
       Quit     -> ExitApplication
```

Skip follows an explicit graph edge to the title layout. It cancels the relevant
intro playbacks and clears the old wait token before accepting another completion;
it does not destroy the session. Settings/credits may initially invoke existing
child modes or scoped legacy services. The surrounding TitleSession remains
alive and owns the resources needed when the title graph resumes.

The GameMode translates a RuntimeResult to the existing mode/session protocol.
For example, the title mode publishes StartCampaign to its TitleSession, which
returns a newly constructed GameSession to the session dispatcher. Ordinary
activity completion becomes ModeCompleted. A child never returns its parent as a
runtime result: the existing synchronous swap mechanism already owns that flow.
Do not add competing successor ownership to RuntimeResult. The sample result
vocabulary is deliberately limited to the frontend; future encounter transitions
should reuse the existing typed mode protocol, not expand this into a global
union of every gameplay operation.

## Boundaries for the first implementation

Implement title slides, music, basic choices and skip first. Prove suspend/resume
and teardown, then migrate ConversationMode against the same interfaces. Extend
the compositor with the existing requirements for speech, positional sound,
video, scrolling, clipping and transitions as each migration needs them. This
reference does not claim its small Sprite/Caption/Layout vocabulary already
covers the full requirements audit.

Remaining implementation decisions include the render-frame representation,
backend playback API, UI widget/layout definitions and exact graph-source
interface. Exception cleanup uses the existing dispatcher failure boundary and
RAII; this design adds no exception-based navigation. Failed construction must
release partially created resources before anything is published to the parent.

Check the standalone declaration sketch with:

```sh
g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror -x c++ \
    -fsyntax-only docs/design/mode-runtime/interfaces.hpp
```

There is no implementation to link or gameplay behavior to test in this proposal.
