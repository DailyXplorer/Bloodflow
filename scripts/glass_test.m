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

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        int wake[2];
        assert(pipe(wake) == 0 && fcntl(wake[0], F_SETFL, O_NONBLOCK) == 0);
        bfl_glass_settle(wake[1]);
        FakeWindow *window = [[FakeWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                           styleMask:NSWindowStyleMaskTitled
                                                             backing:NSBackingStoreBuffered
                                                               defer:NO];
        window.releasedWhenClosed = NO;
        assert([NSApp.windows containsObject:window]);
        assert(!bfl_glass_full() && rings(wake[0]) == 0);
        turn(window, YES, NSWindowDidEnterFullScreenNotification);
        assert(bfl_glass_full() && rings(wake[0]) == 1);
        turn(window, NO, NSWindowDidExitFullScreenNotification);
        assert(!bfl_glass_full() && rings(wake[0]) == 1);
    }
    return 0;
}
