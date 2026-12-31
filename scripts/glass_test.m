#import <Cocoa/Cocoa.h>
#include <fcntl.h>
#include "glass_macos.m"
#undef NDEBUG
#include <assert.h>

@interface FakeWindow : NSWindow
@property BOOL full;
@end
@implementation FakeWindow
- (NSWindowStyleMask)styleMask { return super.styleMask | (self.full ? NSWindowStyleMaskFullScreen : 0); }
@end

static ssize_t rings(int fd) {
    char heard[8];
    return MAX(read(fd, heard, sizeof heard), 0);
}

static void turn(FakeWindow *window, BOOL full, NSNotificationName name) {
    window.full = full;
    [NSNotificationCenter.defaultCenter postNotificationName:name object:window];
}

static NSNotificationName const failed_to_leave = @"BloodUiWindowDidFailToExitFullScreenNotification";

static int veiled(NSWindow *window) {
    int count = 0;
    for (NSWindowButton b = NSWindowCloseButton; b <= NSWindowZoomButton; b++) {
        NSButton *button = [window standardWindowButton:b];
        assert(button);
        count += button.hidden;
    }
    return count;
}

static void run_for(NSTimeInterval seconds) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (end.timeIntervalSinceNow > 0) [NSRunLoop.mainRunLoop runMode:NSDefaultRunLoopMode beforeDate:end];
}

static NSTimeInterval wait_for_buttons(NSWindow *window) {
    NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    NSTimeInterval waited = 0;
    while (veiled(window) && waited < 1) {
        run_for(0.01);
        waited = NSProcessInfo.processInfo.systemUptime - start;
    }
    assert(veiled(window) == 0);
    return waited;
}

static void begin_to_leave(FakeWindow *window) {
    turn(window, YES, NSWindowWillExitFullScreenNotification);
    assert(veiled(window) == 3);
}

static void end_on_a_busy_mac(FakeWindow *window, BOOL full, NSNotificationName end) {
    turn(window, full, end);
    usleep(150000);
    assert(veiled(window) == 3);
    assert(wait_for_buttons(window) >= 0.09);
}

static void fail_to_leave(FakeWindow *window, int wake) {
    begin_to_leave(window);
    end_on_a_busy_mac(window, YES, failed_to_leave);
    assert(bfl_glass_full() && rings(wake) == 0);
}

static void leave_right_after_failing(FakeWindow *window) {
    begin_to_leave(window);
    turn(window, YES, failed_to_leave);
    begin_to_leave(window);
    run_for(0.3);
    assert(veiled(window) == 3);
    end_on_a_busy_mac(window, NO, NSWindowDidExitFullScreenNotification);
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        int wake[2];
        assert(pipe(wake) == 0 && fcntl(wake[0], F_SETFL, O_NONBLOCK) == 0);
        bfl_glass_settle(wake[1]);
        FakeWindow *window = [[FakeWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                           styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                                     NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                             backing:NSBackingStoreBuffered
                                                               defer:NO];
        window.releasedWhenClosed = NO;
        assert([NSApp.windows containsObject:window]);
        assert(!bfl_glass_full() && rings(wake[0]) == 0);
        turn(window, YES, NSWindowDidEnterFullScreenNotification);
        assert(bfl_glass_full() && rings(wake[0]) == 1);
        fail_to_leave(window, wake[0]);
        leave_right_after_failing(window);
        assert(!bfl_glass_full() && rings(wake[0]) == 1);
    }
    return 0;
}
