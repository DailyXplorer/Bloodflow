#define main signin_main
#include "../macos/signin.m"
#undef main

static NSString *const kPage =
    @"<title>waiting</title><script>"
     "onmessage = e => { document.title = e.data };"
     "const page = '<script>opener.postMessage(\"signed in\", \"*\"); LEAVE<' + '/script>';"
     "window.open('', 'provider', 'width=400,height=500').document.write(page);"
     "</script>";

static BOOL waited_for(BOOL (^ready)(void)) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:10];
    while (!ready() && end.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    return ready();
}

static void check(BOOL ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "signin_test: %s\n", what);
    exit(1);
}

static WKWebView *open_page(SignIn *signin, NSString *leave) {
    WKWebView *web = signin.windows.count ? (WKWebView *)signin.windows.firstObject.contentView : [signin openSignIn];
    NSString *page = [kPage stringByReplacingOccurrencesOfString:@"LEAVE" withString:leave];
    [web loadHTMLString:page baseURL:[NSURL URLWithString:@"https://signin.invalid/"]];
    return web;
}

static void answers_and_closes(SignIn *signin) {
    WKWebView *web = open_page(signin, @"window.close()");
    check(waited_for(^{ return [web.title isEqualToString:@"signed in"]; }), "the provider's window did not reach the page that opened it");
    check(waited_for(^{ return (BOOL)(signin.windows.count == 1); }), "the provider's window stayed open");
    check(signin.windows.firstObject.contentView == web, "the sign-in window is gone");
}

static void can_be_closed_by_hand(SignIn *signin) {
    open_page(signin, @"");
    check(waited_for(^{ return (BOOL)(signin.windows.count == 2); }), "no window opened for the provider");
    NSWindow *provider = signin.windows.lastObject;
    check(NSEqualSizes(provider.contentView.frame.size, NSMakeSize(400, 500)), "the provider's window has the wrong size");
    [provider close];
    check(waited_for(^{ return (BOOL)(signin.windows.count == 1); }), "closing the provider's window ended the sign-in");
}

int main(void) {
    @autoreleasepool {
        [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyProhibited];
        SignIn *signin = [SignIn new];
        answers_and_closes(signin);
        can_be_closed_by_hand(signin);
        puts("checked the sign-in window: a provider's window answers its page, closes, and can be called off");
    }
    return 0;
}
