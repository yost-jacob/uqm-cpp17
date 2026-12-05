#ifndef UQM_DESIGN_MODE_RUNTIME_INTERFACES_HPP
#define UQM_DESIGN_MODE_RUNTIME_INTERFACES_HPP

// Reference design only. No production includes, SDL types, or implementation.
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace uqm::design::runtime {

using Duration = std::chrono::microseconds;
using NodeId = std::string;
using AssetId = std::string;
using ChoiceId = std::string;
struct Extent { unsigned width, height; };
struct Point { float x, y; };
struct Rect { Point origin; Extent extent; };

// Presentation keeps advancing during a local UI pause; gameplay time does not.
// The host supplies nonnegative elapsed time, excluding time in child modes.
struct FrameTime { Duration elapsed; };
struct RuntimeClocks { Duration simulation; Duration presentation; };
enum class PausePolicy { Running, SimulationPaused };

// Logical input after device mapping, before UI interpretation. An input snapshot
// belongs to one frame. Flight/combat can extend this with held buttons and axes.
enum class Button { Up, Down, Left, Right, Confirm, Back, Skip, Pause, Quit };
struct InputFrame {
    std::vector<Button> pressed;
    std::optional<Extent> resized;
};
struct ChoiceSelected { ChoiceId id; };
struct SkipRequested {};
struct MenuClosed {};
using UIEvent = std::variant<ChoiceSelected, SkipRequested, MenuClosed>;
struct UIInput {
    InputFrame unconsumed; // UI removes input it handled; no double activation.
    std::vector<UIEvent> events;
};

// Tokens distinguish concurrent/replaced playbacks, including the same asset.
// Tokens are unique for this runtime's lifetime. They are not resource pointers.
struct PlaybackId { std::uint64_t value; };
enum class PlaybackEnd { Finished, Skipped, Cancelled, Failed };
struct PlaybackEnded { PlaybackId id; PlaybackEnd reason; };
struct PlaybackCue { PlaybackId id; std::string name; };
using PresentationEvent = std::variant<PlaybackEnded, PlaybackCue>;

// These are results for the enclosing mode/session to interpret. No session is
// constructed by the graph, compositor or UI. Production maps them to its existing
// ModeResult / SessionResult rather than introducing another dispatcher.
struct ActivityCompleted {};
struct StartCampaign {};
struct LoadCampaign { unsigned slot; };
struct StartArcade {};
struct ExitApplication {};
using RuntimeResult = std::variant<ActivityCompleted, StartCampaign,
    LoadCampaign, StartArcade, ExitApplication>;

struct Choice {
    ChoiceId id;
    std::string text;
    bool enabled = true;
};
struct ChoiceMenu { std::string title; std::vector<Choice> choices; };
struct Layout { std::string id; Extent viewport; }; // UI computes pane rectangles.
struct Sprite {
    std::string id;
    AssetId image;
    Point position;
    float rotation = 0;
    int layer = 0;
};
struct Caption { std::string id, text; Rect bounds; int layer = 0; };

enum class SyncClock { Presentation, AudioPosition };
struct Playback {
    AssetId animation; // Empty permits audio-only playback.
    AssetId audio;     // Empty permits animation-only playback.
    SyncClock clock = SyncClock::Presentation;
    bool loop = false;
};

class RenderFrame;       // Immutable composed output; backend representation TBD.
class AssetCache;        // Session-owned immutable assets; implementation TBD here.
class GameConfiguration; // Application-owned mutable setup; production type exists.
class Renderer {
public:
    virtual ~Renderer() = default;
    // Borrow only until return; renderer retains any asynchronous backend leases.
    virtual void present(const RenderFrame &frame) = 0;
};
class Input {
public:
    virtual ~Input() = default;
    virtual InputFrame poll() = 0;
};
class AudioDevice {
public:
    virtual ~AudioDevice() = default;
    // Backend playback operations belong here; this reference does not choose a
    // mixer library. Runtime playback state belongs to AVCompositor, not this device.
};
struct DeviceServices {
    Renderer &renderer;
    AudioDevice &audio;
    Input &input;
    GameConfiguration &configuration;
};
struct ModeServices {
    DeviceServices &devices; // Application context outlives session and runtime.
    AssetCache &assets;      // Session outlives every hosted runtime.
};

// Simulations request scene changes directly. Implementations copy retained
// arguments and lease assets from the session cache. No request retains a caller's
// stack address. Only the runtime thread receives/drains resulting events.
class Presentation {
public:
    virtual ~Presentation() = default;
    virtual PlaybackId play(const Playback &request) = 0;
    virtual void stop(PlaybackId id) = 0; // Cancelled, not successful completion.
    virtual void skip(PlaybackId id) = 0; // Explicit Skipped result; script decides.
    virtual void setSprite(const Sprite &sprite) = 0;
    virtual void removeSprite(const std::string &id) = 0;
    virtual void setCaption(const Caption &caption) = 0;
    virtual void removeCaption(const std::string &id) = 0;
};

// Simulation asks for semantic UI; the UI owns layout, focus and interaction.
class UserInterface {
public:
    virtual ~UserInterface() = default;
    virtual void showChoices(const ChoiceMenu &menu) = 0;
    virtual void clearChoices() = 0;
    virtual void useLayout(const std::string &id) = 0;
};
class Simulation {
public:
    virtual ~Simulation() = default;
    // initialize runs once after all runtime members are constructed. References
    // below are call-scoped; persistent game-state borrows arrive in constructors.
    virtual void initialize(UserInterface &ui, Presentation &presentation) = 0;
    virtual void input(const InputFrame &input, UserInterface &ui, Presentation &presentation) = 0;
    virtual void event(const UIEvent &event, UserInterface &ui, Presentation &presentation) = 0;
    virtual void event(const PresentationEvent &event, UserInterface &ui, Presentation &presentation) = 0;
    virtual void advance(Duration simulationTime, UserInterface &ui, Presentation &presentation) = 0;
    virtual std::optional<RuntimeResult> result() const = 0;
};
class UI : public UserInterface {
public:
    // Convert input into UI events and the remaining simulation input. Resize
    // recomputes panes without changing story state or graph position.
    virtual UIInput input(const InputFrame &input) = 0;
    virtual void resize(Extent viewport) = 0;
    virtual PausePolicy pausePolicy() const = 0;
    virtual void advance(Duration presentationTime, Presentation &presentation) = 0;
};

// One default compositor for all modes: scene layers, animation players and a
// per-runtime audio mix. Audio-master playback uses observed audio position,
// including seeking/underruns; elapsed ticks alone cannot provide lip sync.
class AVCompositor : public Presentation {
public:
    explicit AVCompositor(ModeServices &services);
    ~AVCompositor() override;
    AVCompositor(AVCompositor &&) noexcept;
    AVCompositor(const AVCompositor &) = delete;
    PlaybackId play(const Playback &) override;
    void stop(PlaybackId) override;
    void skip(PlaybackId) override;
    void setSprite(const Sprite &) override;
    void removeSprite(const std::string &) override;
    void setCaption(const Caption &) override;
    void removeCaption(const std::string &) override;
    void advance(Duration presentationTime);
    // Drain once. Each playback produces at most one terminal event, including
    // replacement/cancellation. Device callbacks never call simulation handlers.
    std::vector<PresentationEvent> takeEvents();
    const RenderFrame &frame() const; // Borrow expires at next mutation/destruction.
    void suspend(); // Freeze this runtime's clocks/playback; relinquish services.
    void resume();  // Reacquire services and rebase playback; no wall-time catch-up.
private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
};

class Runtime {
public:
    virtual ~Runtime() = default;
    virtual void initialize() = 0;
    // nullopt means continue. Result stops advancement; it never means "resume
    // the parent". That handback remains the existing dispatcher's responsibility.
    virtual std::optional<RuntimeResult> advance(FrameTime time, const InputFrame &input) = 0;
    virtual const RenderFrame &frame() const = 0;
    virtual void suspend() = 0;
    virtual void resume() = 0;
};

// Concrete policies are owned by value. Device/state references they contain
// must outlive the runtime. Construct the complete composition before initialize.
// run/suspend/resume remain virtual at the GameMode/Runtime ownership boundary;
// template selection supplies concrete components without another dispatcher.
template<class SimulationType, class UIType, class CompositorType = AVCompositor>
class ModeRuntime final : public Runtime {
public:
    ModeRuntime(SimulationType simulation, UIType ui, CompositorType compositor);
    ModeRuntime(const ModeRuntime &) = delete;
    void initialize() override;
    std::optional<RuntimeResult> advance(FrameTime time, const InputFrame &input) override;
    const RenderFrame &frame() const override;
    void suspend() override;
    void resume() override;
private:
    CompositorType compositor_; // Destroyed last: downstream owners may hold leases.
    UIType ui_;
    SimulationType simulation_;
    bool initialized_ = false;
    bool suspended_ = false;
    std::optional<RuntimeResult> result_;
};

// Graph storage remains replaceable inside the simulation, as agreed for the
// conversation engine. Definition loading is separate from graph execution.
class ContiguousGraph;
template<class Domain, class Graph = ContiguousGraph> class GraphSimulation;
class TitleScript;
class TitleUI;
using TitleRuntime = ModeRuntime<GraphSimulation<TitleScript>, TitleUI>;

} // namespace uqm::design::runtime
#endif
