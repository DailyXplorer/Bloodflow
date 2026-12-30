#import <Cocoa/Cocoa.h>
#import <Security/Security.h>
#import <WebKit/WebKit.h>
#include <libproc.h>
#include <unistd.h>

static NSString *const kService = @"bloodflow";
static NSString *const kAccount = @"deezer";
static NSString *const kStart = @"https://www.deezer.com/login";
static const NSSize kSize = {520, 720};

static NSDictionary *vault_key(void) {
    return @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: kService,
        (__bridge id)kSecAttrAccount: kAccount,
    };
}

static BOOL vault_clear(void) {
    OSStatus rc = SecItemDelete((__bridge CFDictionaryRef)vault_key());
    return rc == errSecSuccess || rc == errSecItemNotFound;
}

static BOOL vault_save(NSString *cookie) {
    if (!vault_clear()) return NO;
    NSMutableDictionary *item = [vault_key() mutableCopy];
    item[(__bridge id)kSecValueData] = [cookie dataUsingEncoding:NSUTF8StringEncoding];
    item[(__bridge id)kSecAttrLabel] = @"Bloodflow Deezer session";
    return SecItemAdd((__bridge CFDictionaryRef)item, NULL) == errSecSuccess;
}

static NSString *vault_load(void) {
    NSMutableDictionary *query = [vault_key() mutableCopy];
    query[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef found = NULL;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &found) != errSecSuccess) return nil;
    return [[NSString alloc] initWithData:CFBridgingRelease(found) encoding:NSUTF8StringEncoding];
}

static NSString *path_of(pid_t pid) {
    char path[PROC_PIDPATHINFO_MAXSIZE] = {0};
    return proc_pidpath(pid, path, sizeof(path)) > 0 ? @(path) : @"";
}

static BOOL asked_by_bloodflow(void) {
    NSString *home = path_of(getpid()).stringByDeletingLastPathComponent;
    return [path_of(getppid()) isEqualToString:[home stringByAppendingPathComponent:@"bloodflow-gui"]];
}

static int hand_over(NSString *cookie) {
    if (!cookie.length) return 1;
    puts(cookie.UTF8String);
    return fflush(stdout) == 0 ? 0 : 1;
}

static BOOL is_deezer(NSString *domain) {
    return [domain isEqualToString:@"deezer.com"] || [domain hasSuffix:@".deezer.com"];
}

static NSString *session_from(NSArray<NSHTTPCookie *> *cookies) {
    for (NSHTTPCookie *c in cookies)
        if (is_deezer(c.domain) && [c.name isEqualToString:@"arl"] && c.value.length) return c.value;
    return nil;
}

@interface SignIn : NSObject <NSApplicationDelegate, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate, WKHTTPCookieStoreObserver>
@property(nonatomic) NSMutableArray<NSWindow *> *windows;
@property(nonatomic) dispatch_source_t parent;
@end

@implementation SignIn

- (void)addMenu {
    NSMenu *bar = [NSMenu new];
    NSMenuItem *app = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    app.submenu = [NSMenu new];
    [app.submenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [app.submenu addItemWithTitle:@"Cancel Sign In" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenuItem *edit = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    edit.submenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit.submenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit.submenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit.submenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit.submenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit.submenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = bar;
}

- (void)leaveWithParent {
    self.parent = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)getppid(), DISPATCH_PROC_EXIT, dispatch_get_main_queue());
    dispatch_source_set_event_handler(self.parent, ^{ exit(1); });
    dispatch_resume(self.parent);
}

- (void)stayWithParent {
    pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    BOOL ours = front == getppid() || front == getpid();
    for (NSWindow *window in self.windows) window.level = ours ? NSFloatingWindowLevel : NSNormalWindowLevel;
    if (!ours) return;
    [NSApp unhideWithoutActivation];
    for (NSWindow *window in self.windows) [window orderFrontRegardless];
}

- (void)followParent {
    NSNotificationCenter *center = NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSNotificationName name in @[NSWorkspaceDidActivateApplicationNotification, NSWorkspaceActiveSpaceDidChangeNotification])
        [center addObserver:self selector:@selector(stayWithParent) name:name object:nil];
}

- (WKWebView *)openWindow:(NSSize)size with:(WKWebViewConfiguration *)config {
    NSRect frame = {NSZeroPoint, size};
    WKWebView *web = [[WKWebView alloc] initWithFrame:frame configuration:config];
    web.navigationDelegate = self;
    web.UIDelegate = self;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable;
    NSWindow *window = [[NSWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.title = @"Sign in to Deezer";
    window.contentView = web;
    window.delegate = self;
    window.level = NSFloatingWindowLevel;
    window.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (!self.windows) self.windows = [NSMutableArray array];
    [self.windows addObject:window];
    [window center];
    [window makeKeyAndOrderFront:nil];
    return web;
}

- (WKWebView *)openSignIn {
    WKWebViewConfiguration *config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    config.applicationNameForUserAgent = @"Version/26.0 Safari/605.1.15";
    [config.websiteDataStore.httpCookieStore addObserver:self];
    return [self openWindow:kSize with:config];
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [self addMenu];
    [self leaveWithParent];
    [self followParent];
    WKWebView *web = [self openSignIn];
    [NSApp activateIgnoringOtherApps:YES];
    [web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:kStart]]];
}

- (void)windowWillClose:(NSNotification *)note {
    NSWindow *closing = note.object;
    if (closing == self.windows.firstObject) exit(1);
    dispatch_async(dispatch_get_main_queue(), ^{ [self.windows removeObject:closing]; });
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app { exit(1); }

- (void)webView:(WKWebView *)web didCommitNavigation:(WKNavigation *)nav {
    web.window.subtitle = web.URL.host ?: @"";
}

- (void)lookIn:(WKHTTPCookieStore *)store {
    [store getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
        NSString *session = session_from(cookies);
        if (!session) return;
        if (!vault_save(session)) fputs("the Keychain did not keep the session\n", stderr);
        exit(hand_over(session));
    }];
}

- (void)cookiesDidChangeInCookieStore:(WKHTTPCookieStore *)store { [self lookIn:store]; }

- (void)webView:(WKWebView *)web didFinishNavigation:(WKNavigation *)nav {
    [self lookIn:web.configuration.websiteDataStore.httpCookieStore];
}

- (void)webView:(WKWebView *)web didFailProvisionalNavigation:(WKNavigation *)nav withError:(NSError *)error {
    if (error.code == NSURLErrorCancelled) return;
    web.window.subtitle = error.localizedDescription;
}

- (WKWebView *)webView:(WKWebView *)web createWebViewWithConfiguration:(WKWebViewConfiguration *)config forNavigationAction:(WKNavigationAction *)action windowFeatures:(WKWindowFeatures *)features {
    NSSize size = NSMakeSize(features.width.doubleValue ?: kSize.width, features.height.doubleValue ?: kSize.height);
    return [self openWindow:size with:config];
}

- (void)webViewDidClose:(WKWebView *)web { [web.window close]; }

@end

static int run_window(void) {
    NSApplication *app = NSApplication.sharedApplication;
    SignIn *delegate = [SignIn new];
    app.delegate = delegate;
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [app run];
    return 1;
}

static int answer(NSString *verb) {
    if ([verb isEqualToString:@"signin"]) return run_window();
    if ([verb isEqualToString:@"session"]) return hand_over(vault_load());
    if ([verb isEqualToString:@"signout"]) return vault_clear() ? 0 : 1;
    return 2;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc != 2 || !asked_by_bloodflow()) {
            fputs("bloodflow-signin is started by bloodflow\n", stderr);
            return 2;
        }
        return answer(@(argv[1]));
    }
}
