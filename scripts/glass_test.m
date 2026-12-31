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

static int veiled(NSWindow *window) {
    int count = 0;
    for (NSWindowButton b = NSWindowCloseButton; b <= NSWindowZoomButton; b++) {
        NSButton *button = [window standardWindowButton:b];
        assert(button);
        count += button.hidden;
    }
    return count;
}

static void wait_for_buttons(NSWindow *window) {
    NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:2];
    while (veiled(window) && limit.timeIntervalSinceNow > 0) {
        [NSRunLoop.mainRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    assert(veiled(window) == 0);
}

static void leave_with_veiled_buttons(FakeWindow *window, BOOL full, NSNotificationName end) {
    assert(veiled(window) == 0);
    turn(window, YES, NSWindowWillExitFullScreenNotification);
    assert(veiled(window) == 3);
    turn(window, full, end);
    assert(veiled(window) == 3);
    wait_for_buttons(window);
}

static void fail_to_leave(FakeWindow *window, int wake) {
    leave_with_veiled_buttons(window, YES, @"BloodUiWindowDidFailToExitFullScreenNotification");
    assert(bfl_glass_full() && rings(wake) == 0);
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
        leave_with_veiled_buttons(window, NO, NSWindowDidExitFullScreenNotification);
        assert(!bfl_glass_full() && rings(wake[0]) == 1);
    }
    return 0;
}
