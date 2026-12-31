#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>
#include <stdatomic.h>
#include <unistd.h>

static const int64_t old_picture_ns = 100 * NSEC_PER_MSEC;
static atomic_int glass_seen = 1;
static int exits_begun;

static void look_again(void) {
    int seen = 0;
    for (NSWindow *w in NSApp.windows) {
        if (w.occlusionState & NSWindowOcclusionStateVisible) seen = 1;
    }
    atomic_store(&glass_seen, seen);
}

static void (*set_count)(id, SEL, NSUInteger);

static void set_two(id layer, SEL name, NSUInteger count) { set_count(layer, name, MIN(count, 2)); }

static void spare_buffers(void) {
    Method m = class_getInstanceMethod(CAMetalLayer.class, @selector(setMaximumDrawableCount:));
    if (!m || set_count) return;
    set_count = (void (*)(id, SEL, NSUInteger))method_getImplementation(m);
    method_setImplementation(m, (IMP)set_two);
}

static void watch(NSNotificationName name, void (^heard)(void)) {
    [NSNotificationCenter.defaultCenter addObserverForName:name
                                                   object:nil
                                                    queue:NSOperationQueue.mainQueue
                                               usingBlock:^(NSNotification *note) {
                                                   (void)note;
                                                   heard();
                                               }];
}

static void veil_buttons(NSWindow *window, BOOL veiled) {
    for (NSWindowButton b = NSWindowCloseButton; b <= NSWindowZoomButton; b++) {
        [window standardWindowButton:b].hidden = veiled;
    }
}

static void veil_buttons_on(NSNotificationName name) {
    [NSNotificationCenter.defaultCenter addObserverForName:name
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *note) {
                                                    exits_begun++;
                                                    veil_buttons(note.object, YES);
                                                }];
}

static void unveil_buttons_later(NSWindow *window) {
    int ended = exits_begun;
    dispatch_async(dispatch_get_main_queue(), ^{
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, old_picture_ns), dispatch_get_main_queue(), ^{
            if (ended == exits_begun) veil_buttons(window, NO);
        });
    });
}

static void unveil_buttons_after(NSNotificationName name) {
    [NSNotificationCenter.defaultCenter addObserverForName:name
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *note) { unveil_buttons_later(note.object); }];
}

void bfl_glass_settle(int32_t wake) {
    @autoreleasepool {
        spare_buffers();
        watch(NSWindowDidChangeOcclusionStateNotification, ^{ look_again(); });
        watch(NSWindowDidEnterFullScreenNotification, ^{ write(wake, "", 1); });
        watch(NSWindowDidExitFullScreenNotification, ^{ write(wake, "", 1); });
        veil_buttons_on(NSWindowWillExitFullScreenNotification);
        unveil_buttons_after(NSWindowDidExitFullScreenNotification);
        unveil_buttons_after(@"BloodUiWindowDidFailToExitFullScreenNotification");
    }
}

void bfl_glass_keep_title_bar(void) {}

int bfl_glass_seen(void) { return atomic_load(&glass_seen); }

int bfl_glass_full(void) {
    for (NSWindow *w in NSApp.windows) {
        if (w.styleMask & NSWindowStyleMaskFullScreen) return 1;
    }
    return 0;
}
