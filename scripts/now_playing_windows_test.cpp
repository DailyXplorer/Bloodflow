#include <windows.h>
#include <shobjidl.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

extern "C" {
#include "now_playing.h"
void bfl_glass_ring(void);
}

using namespace winrt::Windows::Media::Control;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Session = GlobalSystemMediaTransportControlsSession;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

static constexpr wchar_t kMe[] = L"DailyXplorer.Bloodflow.Test";
static constexpr uint32_t kAll = BFL_CAN_PLAY | BFL_CAN_NEXT | BFL_CAN_PREV | BFL_CAN_SEEK;
static std::atomic<int> rings;

extern "C" void bfl_glass_ring(void) { rings++; }

static void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "now_playing_windows_test: %s\n", what);
    std::exit(1);
}

static void pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    Sleep(10);
}

static bool waited_for(const std::function<bool()> &ready) {
    ULONGLONG end = GetTickCount64() + 10000;
    while (!ready() && GetTickCount64() < end) pump();
    return ready();
}

template <typename Async>
static auto wait_for(const Async &work) {
    waited_for([&] { return work.Status() != winrt::Windows::Foundation::AsyncStatus::Started; });
    return work.GetResults();
}

static void show(uint32_t state, uint64_t pos_ms, uint32_t allows, const char *title = "Caf\xc3\xa9") {
    BflNowFacts facts = { pos_ms, 200000, state, allows };
    bfl_now_show(reinterpret_cast<const uint8_t *>(title), strlen(title), reinterpret_cast<const uint8_t *>("Band"), 4,
                 reinterpret_cast<const uint8_t *>("LP"), 2, &facts);
}

static Session mine(const Manager &manager) {
    for (const Session &each : manager.GetSessions())
        if (each.SourceAppUserModelId() == kMe) return each;
    return nullptr;
}

static Session wait_for_mine(const Manager &manager) {
    Session found = nullptr;
    check(waited_for([&] { return (found = mine(manager)) != nullptr; }), "Windows never listed the song");
    return found;
}

static bool is_shown(const Session &session, Status status, winrt::hstring title) {
    auto song = wait_for(session.TryGetMediaPropertiesAsync());
    return song && song.Title() == title && session.GetPlaybackInfo().PlaybackStatus() == status;
}

static void facts_reach_windows(const Manager &manager) {
    show(BFL_NOW_PLAYING, 12500, kAll);
    Session session = wait_for_mine(manager);
    check(waited_for([&] { return is_shown(session, Status::Playing, L"Caf\u00e9"); }), "the title did not arrive");
    auto song = wait_for(session.TryGetMediaPropertiesAsync());
    check(song.Artist() == L"Band" && song.AlbumTitle() == L"LP", "the artist or the album is wrong");
    check(waited_for([&] { return session.GetTimelineProperties().EndTime() == std::chrono::seconds(200); }), "the length is wrong");
    check(session.GetTimelineProperties().Position() >= std::chrono::milliseconds(12500), "the position is wrong");
    show(BFL_NOW_PAUSED, 13000, kAll);
    check(waited_for([&] { return session.GetPlaybackInfo().PlaybackStatus() == Status::Paused; }), "a pause did not arrive");
}

static void artwork_comes_and_goes(const Manager &manager) {
    std::vector<uint8_t> red(64 * 64 * 4);
    for (size_t i = 0; i < red.size(); i += 4) red[i] = red[i + 3] = 255;
    bfl_now_art(red.data(), red.size(), 64);
    show(BFL_NOW_PLAYING, 0, kAll);
    Session session = wait_for_mine(manager);
    check(waited_for([&] { return wait_for(session.TryGetMediaPropertiesAsync()).Thumbnail() != nullptr; }), "the cover did not arrive");
    auto picture = wait_for(wait_for(session.TryGetMediaPropertiesAsync()).Thumbnail().OpenReadAsync());
    check(picture.Size() > 0, "the cover is empty");
    bfl_now_art(red.data(), 3, 64);
    show(BFL_NOW_PLAYING, 0, kAll, "Next");
    check(waited_for([&] { return wait_for(session.TryGetMediaPropertiesAsync()).Thumbnail() == nullptr; }), "the old cover stayed");
}

static uint32_t next_order(BflNowOrder &order) {
    waited_for([&] { return bfl_now_take(&order) != 0; });
    return order.kind;
}

static void keys_become_orders(const Manager &manager) {
    show(BFL_NOW_PAUSED, 0, kAll);
    Session session = wait_for_mine(manager);
    check(waited_for([&] { return session.GetPlaybackInfo().Controls().IsNextEnabled(); }), "the keys are not enabled");
    BflNowOrder order = {};
    rings = 0;
    wait_for(session.TryPlayAsync());
    check(next_order(order) == BFL_ORDER_PLAY, "play is not an order");
    show(BFL_NOW_PLAYING, 0, kAll);
    check(waited_for([&] { return session.GetPlaybackInfo().PlaybackStatus() == Status::Playing; }), "the song did not start for Windows");
    wait_for(session.TryPauseAsync());
    check(next_order(order) == BFL_ORDER_PAUSE, "pause is not an order");
    wait_for(session.TrySkipNextAsync());
    check(next_order(order) == BFL_ORDER_NEXT, "next is not an order");
    wait_for(session.TrySkipPreviousAsync());
    check(next_order(order) == BFL_ORDER_PREV, "previous is not an order");
    wait_for(session.TryChangePlaybackPositionAsync(612500000));
    check(next_order(order) == BFL_ORDER_SEEK && order.pos_ms == 61250, "a seek is not an order");
    check(rings == 5, "an order did not ring the window");
}

static void what_cannot_be_done_is_refused(const Manager &manager) {
    show(BFL_NOW_PAUSED, 0, BFL_CAN_SEEK);
    Session session = wait_for_mine(manager);
    check(waited_for([&] { return !session.GetPlaybackInfo().Controls().IsNextEnabled(); }), "next stayed enabled");
    wait_for(session.TrySkipNextAsync());
    for (int i = 0; i < 30; i++) pump();
    BflNowOrder order;
    check(!bfl_now_take(&order), "next went through while it was off");
}

static void stop_leaves_nothing_behind(const Manager &manager) {
    show(BFL_NOW_STOPPED, 0, BFL_CAN_PLAY);
    check(waited_for([&] { return !mine(manager); }), "the song stayed after a stop");
    show(BFL_NOW_PLAYING, 0, kAll);
    wait_for_mine(manager);
    bfl_now_close();
    check(waited_for([&] { return !mine(manager); }), "the song stayed after the app closed");
    check(bfl_now_open(-1) == 1, "it does not open again");
    bfl_now_close();
}

int main() {
    SetCurrentProcessExplicitAppUserModelID(kMe);
    check(bfl_now_open(-1) == 1, "Windows offers no media controls");
    {
        Manager manager = wait_for(Manager::RequestAsync());
        facts_reach_windows(manager);
        artwork_comes_and_goes(manager);
        keys_become_orders(manager);
        what_cannot_be_done_is_refused(manager);
        stop_leaves_nothing_behind(manager);
    }
    std::puts("checked media keys: title, cover, length, orders and refusals, through Windows itself");
    std::fflush(stdout);
    std::_Exit(0);
}
