// The program leaving the screen and coming back.
//
// AppLifecycle pins the two actions a game registers on the platform: the suspend action runs when the
// platform reports the program leaving the screen, the resume action when it reports the return, and a
// registration replaces the one before it. These run on every platform, through MockPlatform.
//
// AppLifecycleAndroid pins what the Android platform does at those two moments, by posting SDL's own
// application events to an SdlPlatform: SDL runs the platform's watch as each event is posted, on the
// posting thread, which is what the program's event pump does when the program leaves the screen. A
// machine on its own thread parks and holds, its battery save on disk; the game's suspend action sees it
// parked; the machine serves a state call and stops while parked; on the return it steps on at the
// hardware's rate owing nothing, the resume action runs before the next refresh, and that refresh covers
// no time; the audio production thread produces nothing while the program is off the screen. On the
// desktop a program is never suspended, and these cases skip.
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/audio_system.h"
#include "retropp/engine_config.h"
#include "retropp/gb_audio.h"
#include "retropp/memory_region.h"
#include "retropp/sdl_platform.h"
#include "retropp/vm.h"
#include "src/sdl_platform_testing.h"
#include "src/vm/run_governor.h"
#include "src/vm/vm_testing.h"
#include "tests/authored_cartridge.h"

#include "mock_platform.h"

namespace retropp {
namespace {

using test::MockPlatform;
using namespace std::chrono_literals;

TEST(AppLifecycle, TheSuspendActionRunsWhenTheProgramLeavesTheScreen) {
    MockPlatform platform{0};
    int runs = 0;
    platform.suspendAction([&] { ++runs; });

    platform.enterBackground();
    EXPECT_EQ(runs, 1);

    platform.enterForeground();
    EXPECT_EQ(runs, 1);  // the return runs the resume action, not this one
}

TEST(AppLifecycle, TheResumeActionRunsWhenItReturns) {
    MockPlatform platform{0};
    int runs = 0;
    platform.resumeAction([&] { ++runs; });

    platform.enterBackground();
    EXPECT_EQ(runs, 0);  // leaving runs the suspend action, not this one

    platform.enterForeground();
    EXPECT_EQ(runs, 1);
}

TEST(AppLifecycle, ARegistrationReplacesTheActionBeforeIt) {
    MockPlatform platform{0};
    int first = 0;
    int second = 0;
    platform.suspendAction([&] { ++first; });
    platform.suspendAction([&] { ++second; });
    platform.resumeAction([&] { first += 10; });
    platform.resumeAction([&] { second += 10; });

    platform.enterBackground();
    platform.enterForeground();
    EXPECT_EQ(first, 0);
    EXPECT_EQ(second, 11);
}

// ── On Android ──────────────────────────────────────────────────────────────────────────────────

constexpr const char* kNeverSuspended = "On the desktop a program is never suspended; there is nothing to park.";

// A Game Boy frame: 70,224 cycles of a 4,194,304 Hz clock.
constexpr double kFramesPerSecond = 4'194'304.0 / 70'224.0;

// Counts frames into high RAM and stores the count in the cartridge's battery-backed RAM each frame, so
// the battery save changes every frame and its first byte names the frame that wrote it.
constexpr const char* kCountsIntoItsBattery = R"(
    ld a, $0A
    ld [$0000], a       ; unlock the cartridge's RAM
    ld a, $01
    ldh [$FFFF], a      ; IE: VBlank only
    xor a
    ldh [$FF80], a      ; the frame counter
    ldh [$FF0F], a
    ei
loop:
    halt
    nop
    ldh a, [$FF80]
    inc a
    ldh [$FF80], a
    ld [$A000], a       ; the battery's first byte: the same count
    jr loop
)";

std::vector<std::uint8_t> countingCartridge(Vm& assembler) {
    std::vector<std::uint8_t> rom =
        testing::authorCartridge(testing::kSmallestCartridge, testing::kMbc3RamBattery, testing::kRam8K);
    rom[0x040] = 0xD9;  // VBlank: reti
    rom[0x100] = 0x00;  // entry: nop
    rom[0x101] = 0xC3;
    rom[0x102] = 0x50;
    rom[0x103] = 0x01;  // jp $0150
    rom[0x900] = 0xC9;  // ret past the CGB overlay window
    const std::vector<std::uint8_t> code = assembler.assemble(kCountsIntoItsBattery);
    std::copy(code.begin(), code.end(), rom.begin() + 0x150);
    return rom;
}

struct Places {
    MemoryRegion counter;
};

// Post one of SDL's application events. SDL runs the platform's watch before the call returns.
void post(SDL_EventType type) {
    SDL_Event event{};
    event.type = type;
    SDL_PushEvent(&event);
}

// The program leaving the screen, and coming back, as SDL reports each on Android.
void leave(SdlPlatform& platform) {
    post(SDL_EVENT_WILL_ENTER_BACKGROUND);
    post(SDL_EVENT_DID_ENTER_BACKGROUND);
    platform.pumpEvents();
}
void comeBack(SdlPlatform& platform) {
    post(SDL_EVENT_WILL_ENTER_FOREGROUND);
    post(SDL_EVENT_DID_ENTER_FOREGROUND);
    platform.pumpEvents();
}

// An input-only platform and a keyed machine on its own thread, its files under a directory of the case's
// own. The machine counts frames into high RAM and into its battery.
class AndroidScene {
public:
    AndroidScene()
        : platform_(detail::SdlPlatformTestAccess::inputOnly(EngineConfig{})),
          root_(std::filesystem::temp_directory_path() /
                (std::string("retropp-lifecycle-") +
                 ::testing::UnitTest::GetInstance()->current_test_info()->name())),
          machine_(VMPlatform::GameBoyColor, VmConfig{.key = "lifecycle"}) {
        std::filesystem::remove_all(root_);
        vm::VmTestAccess::saveFilesAt(machine_, root_);
        machine_.hostRom(countingCartridge(machine_));
        places_ = machine_.registerRegions(
            regions(region(&Places::counter, MemoryRegion{.at = 0xFF80, .size = 1, .count = 1}, "counter")));
    }
    ~AndroidScene() {
        comeBack(*platform_);  // the gate is open for the next case
        machine_.stop();
        std::filesystem::remove_all(root_);
    }
    AndroidScene(const AndroidScene&)            = delete;
    AndroidScene& operator=(const AndroidScene&) = delete;

    [[nodiscard]] SdlPlatform& platform() { return *platform_; }
    [[nodiscard]] Vm&          machine() { return machine_; }
    [[nodiscard]] std::uint8_t counter() { return machine_.read(places_, &Places::counter, 0).at(0); }

    // The battery file's first byte.
    [[nodiscard]] std::uint8_t batteryOnDisk() const {
        std::ifstream in(root_ / "VM" / "lifecycle" / "battery.sav", std::ios::binary);
        const std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        return bytes.empty() ? 0 : static_cast<std::uint8_t>(bytes[0]);
    }

private:
    std::unique_ptr<SdlPlatform> platform_;
    std::filesystem::path        root_;
    Vm                           machine_;
    RegionMapId<Places>          places_;
};

TEST(AppLifecycleAndroid, AMachineOnItsOwnThreadHoldsWhileTheProgramIsOffTheScreen) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    scene.machine().run();
    std::this_thread::sleep_for(100ms);
    leave(scene.platform());

    const std::uint8_t held = scene.counter();
    std::this_thread::sleep_for(200ms);
    EXPECT_GT(held, 0u) << "the machine never ran";
    EXPECT_EQ(scene.counter(), held) << "the machine stepped while the program was off the screen";
}

TEST(AppLifecycleAndroid, ResumesAtTheHardwaresRateOwingNothing) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    scene.machine().run();
    std::this_thread::sleep_for(100ms);
    leave(scene.platform());
    std::this_thread::sleep_for(200ms);  // the time away: 12 frames the machine must not owe

    const std::uint8_t parked = scene.counter();
    const auto         back   = std::chrono::steady_clock::now();
    comeBack(scene.platform());
    std::this_thread::sleep_for(250ms);
    const std::uint8_t later   = scene.counter();
    const double       elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - back).count();

    const auto   stepped  = static_cast<std::uint8_t>(later - parked);
    const double expected = elapsed * kFramesPerSecond;
    EXPECT_NEAR(stepped, expected, 3.0) << "the machine stepped " << int{stepped} << " frames in " << elapsed
                                        << " s back on the screen";
}

TEST(AppLifecycleAndroid, TheBatterySaveIsOnDiskWhenTheGateCloses) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    scene.machine().run();
    std::this_thread::sleep_for(300ms);  // well inside the interval between two battery writes
    leave(scene.platform());

    const std::uint8_t frame = scene.counter();
    EXPECT_GT(frame, 1u);
    EXPECT_EQ(scene.batteryOnDisk(), frame) << "the file does not hold what the guest stored last";
}

TEST(AppLifecycleAndroid, TheSuspendActionSeesAParkedMachine) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    std::uint8_t first  = 0;
    std::uint8_t second = 0;
    scene.platform().suspendAction([&] {
        first = scene.counter();
        std::this_thread::sleep_for(50ms);
        second = scene.counter();
    });
    scene.machine().run();
    std::this_thread::sleep_for(100ms);
    leave(scene.platform());

    EXPECT_GT(first, 0u);
    EXPECT_EQ(second, first) << "the machine stepped while the suspend action ran";
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(scene.counter(), first);
}

TEST(AppLifecycleAndroid, TheResumeActionRunsBeforeTheFirstFrameAfter) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    int          refreshes          = 0;
    int          refreshesAtResume  = -1;
    int          resumes            = 0;
    std::uint8_t before             = 0;
    std::uint8_t after              = 0;
    scene.platform().resumeAction([&] {
        ++resumes;
        refreshesAtResume = refreshes;
        before            = scene.counter();
        std::this_thread::sleep_for(50ms);
        after = scene.counter();
    });
    scene.machine().run();
    for (int i = 0; i < 3; ++i) {
        (void)scene.platform().waitForRefresh();
        ++refreshes;
    }
    leave(scene.platform());
    EXPECT_EQ(resumes, 0) << "leaving the screen ran the resume action";
    comeBack(scene.platform());
    (void)scene.platform().waitForRefresh();
    ++refreshes;

    EXPECT_EQ(resumes, 1);
    EXPECT_EQ(refreshesAtResume, 3) << "a refresh came between the return and the resume action";
    EXPECT_NE(after, before) << "the machines were not stepping when the resume action ran";
}

TEST(AppLifecycleAndroid, TheFirstFrameAfterResumeCoversNoTime) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    for (int i = 0; i < 3; ++i) (void)platform->waitForRefresh();
    leave(*platform);
    std::this_thread::sleep_for(100ms);  // time away the next frame must not cover
    comeBack(*platform);

    const Refresh first = platform->waitForRefresh();
    EXPECT_EQ(first.frameTime, std::chrono::nanoseconds::zero());
    EXPECT_FALSE(first.fromDisplay);

    const Refresh                  next   = platform->waitForRefresh();
    const std::chrono::nanoseconds period = platform->displayRefreshPeriod();
    EXPECT_GE(next.frameTime, period * 8 / 10);
    EXPECT_LE(next.frameTime, period * 12 / 10);
}

TEST(AppLifecycleAndroid, AStateCallIsServedWhileParked) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    scene.machine().run();
    std::this_thread::sleep_for(100ms);
    leave(scene.platform());

    const auto                      asked = std::chrono::steady_clock::now();
    const std::vector<std::uint8_t> state = scene.machine().state();
    const auto                      took  = std::chrono::steady_clock::now() - asked;
    EXPECT_FALSE(state.empty());
    EXPECT_LT(took, 100ms);
}

TEST(AppLifecycleAndroid, StopCompletesWhileParked) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    AndroidScene scene;
    scene.machine().run();
    std::this_thread::sleep_for(100ms);
    leave(scene.platform());

    const std::uint8_t held = scene.counter();
    scene.machine().stop();
    EXPECT_EQ(scene.counter(), held);
    EXPECT_EQ(scene.batteryOnDisk(), held);
}

TEST(AppLifecycleAndroid, TheProductionThreadTakesNoWakeWhileSuspended) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#endif
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    test::CaptureAudioSink             sink;
    AudioSystem                        audio{AudioKind::Chiptune, sink};
    audio.play(sameboy::diagnosticTone());
    const std::size_t target = kAudioSampleRate / 40;
    const auto filled = [&] {
        const auto until = std::chrono::steady_clock::now() + 2s;
        while (audio.audioStats().framesBuffered < target && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(1ms);
        }
        return audio.audioStats().framesBuffered >= target;
    };
    ASSERT_TRUE(filled()) << "the production thread did not fill the output";

    // On the screen, frames taken from the output are replaced within the interval.
    (void)sink.drain(target / 2);
    const std::size_t drainedOn = audio.audioStats().framesBuffered;
    std::this_thread::sleep_for(100ms);
    EXPECT_GT(audio.audioStats().framesBuffered, drainedOn) << "the control: production refills on the screen";
    ASSERT_TRUE(filled());

    // Off the screen, nothing is made. Leaving the screen wakes the production thread once, so it parks;
    // the pass that wake runs is over well within the settle.
    leave(*platform);
    std::this_thread::sleep_for(20ms);
    (void)sink.drain(target / 2);
    const AudioStats drainedOff = audio.audioStats();
    std::this_thread::sleep_for(100ms);
    const AudioStats later = audio.audioStats();
    EXPECT_EQ(later.framesBuffered, drainedOff.framesBuffered);
    EXPECT_EQ(later.framesDropped, drainedOff.framesDropped);
    EXPECT_EQ(later.laneUnderflow, drainedOff.laneUnderflow);
    comeBack(*platform);
}

TEST(AppLifecycleAndroid, TheGovernorContinuesFromTheReturnOwingNothing) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNeverSuspended;
#else
    using Clock = std::chrono::steady_clock;
    const Clock::time_point t0{};
    vm::RunGovernor         gov(4'194'304);
    gov.restart(t0);
    const std::uint64_t owedAtPark = gov.owedThrough(t0 + 100ms);
    EXPECT_EQ(owedAtPark, 419'430u);

    gov.resumeAt(t0 + 10s);  // ten seconds away
    EXPECT_EQ(gov.owedThrough(t0 + 10s), owedAtPark) << "the time away was owed";
    EXPECT_EQ(gov.owedThrough(t0 + 10s + 100ms), 838'860u) << "the carry or the owed count was lost";
#endif
}

}  // namespace
}  // namespace retropp
