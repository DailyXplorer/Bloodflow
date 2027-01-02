#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <libproc.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef BLOODFLOW_FEED
#define BLOODFLOW_FEED "https://api.github.com/repos/DailyXplorer/Bloodflow/releases/latest"
#endif

#ifndef BLOODFLOW_DOWNLOADS
#define BLOODFLOW_DOWNLOADS "https://github.com/DailyXplorer/Bloodflow/releases/download"
#endif

#ifndef UPDATE_KEY
#define UPDATE_KEY ""
#endif

static NSString *const kPage = @"https://github.com/DailyXplorer/Bloodflow/releases/latest";
static NSString *const kImage = @"Bloodflow.dmg";
static NSString *const kList = @"Bloodflow-update.txt";
static NSString *const kApp = @"Bloodflow.app";
static NSString *const kTooNew = @"too-new";
static NSString *const kPart = @"part.dmg";
static NSString *const kReopen = @"n=0; while /bin/kill -0 \"$0\" 2>/dev/null && [ $n -lt 300 ]; do n=$((n+1)); /bin/sleep 0.1; done; exec /usr/bin/open \"$1\"";

@interface Release : NSObject
@property(nonatomic) NSString *version;
@property(nonatomic) BOOL complete;
@end

@implementation Release
@end

static NSString *path_of(pid_t pid) {
    char path[PROC_PIDPATHINFO_MAXSIZE] = {0};
    return proc_pidpath(pid, path, sizeof(path)) > 0 ? @(path) : @"";
}

static NSString *home_dir(void) { return path_of(getpid()).stringByDeletingLastPathComponent; }

static BOOL asked_by_bloodflow(void) {
    return [path_of(getppid()) isEqualToString:[home_dir() stringByAppendingPathComponent:@"bloodflow-gui"]];
}

static NSString *app_path(void) { return home_dir().stringByDeletingLastPathComponent.stringByDeletingLastPathComponent; }

static NSString *shelf(void) {
    const char *home = getenv("HOME");
    return [@(home ? home : "/nonexistent") stringByAppendingPathComponent:@"Library/Caches/bloodflow/update"];
}

static NSString *kept(NSString *file) { return [shelf() stringByAppendingPathComponent:file]; }

static NSString *staged_app(void) { return kept(kApp); }

static BOOL make_shelf(void) {
    NSDictionary *mine = @{NSFilePosixPermissions: @0700};
    return [NSFileManager.defaultManager createDirectoryAtPath:shelf() withIntermediateDirectories:YES attributes:mine error:NULL];
}

static void drop(NSString *path) { [NSFileManager.defaultManager removeItemAtPath:path error:NULL]; }

static void clear_shelf(void) {
    for (NSString *file in @[kPart, kImage, kList, kApp, kTooNew]) drop(kept(file));
}

static int say(NSString *line) {
    puts(line.UTF8String);
    return fflush(stdout) == 0 ? 0 : 1;
}

static BOOL is_version(NSString *text) {
    return [text rangeOfString:@"^[0-9]{1,6}(\\.[0-9]{1,6}){1,3}$" options:NSRegularExpressionSearch].location == 0;
}

static NSString *version_of(NSString *app) {
    NSURL *plist = [NSURL fileURLWithPath:[app stringByAppendingPathComponent:@"Contents/Info.plist"]];
    id found = [NSDictionary dictionaryWithContentsOfURL:plist error:NULL][@"CFBundleShortVersionString"];
    return [found isKindOfClass:NSString.class] && is_version(found) ? found : nil;
}

static BOOL is_newer(NSString *version) {
    NSString *mine = version_of(app_path());
    return mine && version && [version compare:mine options:NSNumericSearch] == NSOrderedDescending;
}

static SecStaticCodeRef open_code(NSString *app) {
    SecStaticCodeRef code = NULL;
    NSURL *url = [NSURL fileURLWithPath:app];
    return SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &code) == errSecSuccess ? code : NULL;
}

static BOOL names_a_signer(SecRequirementRef rule) {
    CFStringRef text = NULL;
    if (SecRequirementCopyString(rule, kSecCSDefaultFlags, &text) != errSecSuccess) return NO;
    return ![(__bridge_transfer NSString *)text containsString:@"cdhash"];
}

static SecRequirementRef copy_name_rule(SecStaticCodeRef code) {
    CFDictionaryRef info = NULL;
    if (SecCodeCopySigningInformation(code, kSecCSDefaultFlags, &info) != errSecSuccess) return NULL;
    NSString *name = ((__bridge_transfer NSDictionary *)info)[(__bridge id)kSecCodeInfoIdentifier];
    if (!name) return NULL;
    SecRequirementRef rule = NULL;
    NSString *text = [NSString stringWithFormat:@"identifier \"%@\"", name];
    return SecRequirementCreateWithString((__bridge CFStringRef)text, kSecCSDefaultFlags, &rule) == errSecSuccess ? rule : NULL;
}

static SecRequirementRef copy_own_rule(void) {
    SecStaticCodeRef code = open_code(app_path());
    if (!code) return NULL;
    SecRequirementRef rule = NULL;
    OSStatus rc = SecCodeCopyDesignatedRequirement(code, kSecCSDefaultFlags, &rule);
    if (rc == errSecSuccess && !names_a_signer(rule)) {
        CFRelease(rule);
        rule = copy_name_rule(code);
    }
    CFRelease(code);
    return rule;
}

static BOOL is_genuine(NSString *app) {
    SecRequirementRef rule = copy_own_rule();
    if (!rule) return NO;
    SecStaticCodeRef code = open_code(app);
    SecCSFlags flags = kSecCSStrictValidate | kSecCSCheckAllArchitectures | kSecCSCheckNestedCode;
    BOOL good = code && SecStaticCodeCheckValidity(code, flags, rule) == errSecSuccess;
    if (code) CFRelease(code);
    CFRelease(rule);
    return good;
}

static BOOL share_disk(NSString *a, NSString *b) {
    struct stat x, y;
    return stat(a.fileSystemRepresentation, &x) == 0 && stat(b.fileSystemRepresentation, &y) == 0 && x.st_dev == y.st_dev;
}

static BOOL can_replace(void) {
    NSString *app = app_path();
    NSString *parent = app.stringByDeletingLastPathComponent;
    if (access(app.fileSystemRepresentation, W_OK) != 0 || access(parent.fileSystemRepresentation, W_OK) != 0) return NO;
    if (!make_shelf() || !share_disk(app, shelf())) return NO;
    SecRequirementRef rule = copy_own_rule();
    if (rule) CFRelease(rule);
    return rule != NULL;
}

static NSURLSessionConfiguration *manners(void) {
    NSURLSessionConfiguration *config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    config.timeoutIntervalForRequest = 30;
    config.HTTPAdditionalHeaders = @{@"User-Agent": @"Bloodflow", @"Accept": @"application/vnd.github+json"};
    return config;
}

static NSInteger status_of(NSURLResponse *answer) {
    return [answer isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *)answer).statusCode : 200;
}

static NSData *read_page(NSURL *page, NSInteger *status) {
    __block NSData *body = nil;
    __block NSInteger code = 0;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    NSURLSession *session = [NSURLSession sessionWithConfiguration:manners()];
    [[session dataTaskWithURL:page completionHandler:^(NSData *data, NSURLResponse *answer, NSError *error) {
        if (!error) {
            body = data;
            code = status_of(answer);
        }
        dispatch_semaphore_signal(done);
    }] resume];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    *status = code;
    return body;
}

static NSString *text_in(NSDictionary *from, NSString *key) {
    id found = [from isKindOfClass:NSDictionary.class] ? from[key] : nil;
    return [found isKindOfClass:NSString.class] ? found : @"";
}

static BOOL has_files(id assets) {
    if (![assets isKindOfClass:NSArray.class]) return NO;
    NSMutableSet *names = [NSMutableSet set];
    for (NSDictionary *asset in assets) [names addObject:text_in(asset, @"name")];
    return [names containsObject:kImage] && [names containsObject:kList];
}

static Release *parse_feed(NSData *body) {
    id root = body ? [NSJSONSerialization JSONObjectWithData:body options:0 error:NULL] : nil;
    NSString *tag = text_in(root, @"tag_name");
    NSString *version = [tag hasPrefix:@"v"] ? [tag substringFromIndex:1] : tag;
    if (!is_version(version)) return nil;
    Release *release = [Release new];
    release.version = version;
    release.complete = has_files(root[@"assets"]);
    return release;
}

static BOOL is_staged(NSString *version) {
    return [version_of(staged_app()) isEqualToString:version] && is_newer(version) && is_genuine(staged_app());
}

// The app says which macOS it needs only once it is unpacked. The note spares another download at each check, until macOS changes.
static NSString *too_new_note(NSString *version) {
    NSOperatingSystemVersion os = NSProcessInfo.processInfo.operatingSystemVersion;
    return [NSString stringWithFormat:@"%@ on %ld.%ld.%ld", version, (long)os.majorVersion, (long)os.minorVersion, (long)os.patchVersion];
}

static BOOL is_too_new(NSString *version) {
    NSString *note = [NSString stringWithContentsOfFile:kept(kTooNew) encoding:NSUTF8StringEncoding error:NULL];
    return [note isEqualToString:too_new_note(version)];
}

static BOOL runs_here(NSString *app) {
    NSURL *plist = [NSURL fileURLWithPath:[app stringByAppendingPathComponent:@"Contents/Info.plist"]];
    NSArray<NSString *> *least = [text_in([NSDictionary dictionaryWithContentsOfURL:plist error:NULL], @"LSMinimumSystemVersion") componentsSeparatedByString:@"."];
    NSInteger parts[3] = {0};
    for (NSUInteger i = 0; i < MIN(least.count, 3); i++) parts[i] = least[i].integerValue;
    return [NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:(NSOperatingSystemVersion){parts[0], parts[1], parts[2]}];
}

static Release *ask_feed(NSInteger *status) {
    NSData *body = read_page([NSURL URLWithString:@BLOODFLOW_FEED], status);
    return *status == 200 ? parse_feed(body) : nil;
}

static BOOL can_fetch(Release *release) {
    return release.complete && strlen(UPDATE_KEY) > 0 && can_replace() && !is_too_new(release.version);
}

@interface Porter : NSObject <NSURLSessionDownloadDelegate>
@property(nonatomic) NSString *into;
@property(nonatomic) dispatch_semaphore_t done;
@property(nonatomic) int64_t told;
@property(nonatomic) BOOL landed;
@end

@implementation Porter

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task didWriteData:(int64_t)bytes totalBytesWritten:(int64_t)got totalBytesExpectedToWrite:(int64_t)all {
    int64_t percent = all > 0 ? got * 100 / all : 0;
    if (percent == self.told) return;
    self.told = percent;
    say([NSString stringWithFormat:@"%lld", percent]);
}

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task didFinishDownloadingToURL:(NSURL *)file {
    if (status_of(task.response) != 200) return;
    drop(self.into);
    self.landed = [NSFileManager.defaultManager moveItemAtURL:file toURL:[NSURL fileURLWithPath:self.into] error:NULL];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error {
    dispatch_semaphore_signal(self.done);
}

@end

static BOOL carry(NSURL *from, NSString *into) {
    Porter *porter = [Porter new];
    porter.into = into;
    porter.done = dispatch_semaphore_create(0);
    NSURLSession *session = [NSURLSession sessionWithConfiguration:manners() delegate:porter delegateQueue:nil];
    [[session downloadTaskWithURL:from] resume];
    dispatch_semaphore_wait(porter.done, DISPATCH_TIME_FOREVER);
    [session finishTasksAndInvalidate];
    return porter.landed;
}

static BOOL has_digest(NSString *file, NSString *wanted) {
    NSData *data = [NSData dataWithContentsOfFile:file options:NSDataReadingMappedIfSafe error:NULL];
    if (!data) return NO;
    unsigned char sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, sum);
    NSMutableString *hex = [NSMutableString string];
    for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++) [hex appendFormat:@"%02x", sum[i]];
    return [hex isEqualToString:wanted];
}

static NSData *from_hex(NSString *hex) {
    NSMutableData *out = [NSMutableData data];
    for (NSUInteger i = 0; i + 1 < hex.length; i += 2) {
        unsigned value = 0;
        if (sscanf([hex substringWithRange:NSMakeRange(i, 2)].UTF8String, "%2x", &value) != 1) return nil;
        unsigned char byte = (unsigned char)value;
        [out appendBytes:&byte length:1];
    }
    return out;
}

static BOOL is_signed(NSString *text, NSString *signature) {
    NSDictionary *kind = @{
        (__bridge id)kSecAttrKeyType: (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
        (__bridge id)kSecAttrKeyClass: (__bridge id)kSecAttrKeyClassPublic,
    };
    NSData *point = from_hex(@UPDATE_KEY), *mark = from_hex(signature), *said = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (!point || !mark || !said) return NO;
    SecKeyRef key = SecKeyCreateWithData((__bridge CFDataRef)point, (__bridge CFDictionaryRef)kind, NULL);
    if (!key) return NO;
    BOOL good = SecKeyVerifySignature(key, kSecKeyAlgorithmECDSASignatureMessageRFC4754SHA256, (__bridge CFDataRef)said, (__bridge CFDataRef)mark, NULL);
    CFRelease(key);
    return good;
}

static NSString *signed_part(NSData *body) {
    NSString *list = body ? [[NSString alloc] initWithData:body encoding:NSUTF8StringEncoding] : nil;
    NSRange last = [list rangeOfString:@"[0-9a-f]{128}\n$" options:NSRegularExpressionSearch];
    if (!list || last.location == NSNotFound) return nil;
    NSString *text = [list substringToIndex:last.location];
    return is_signed(text, [list substringWithRange:NSMakeRange(last.location, 128)]) ? text : nil;
}

static NSURL *download_of(Release *release, NSString *file) {
    return [NSURL URLWithString:[NSString stringWithFormat:@"%s/v%@/%@", BLOODFLOW_DOWNLOADS, release.version, file]];
}

static NSString *listed_version(NSData *list) {
    NSString *text = list ? [[NSString alloc] initWithData:list encoding:NSUTF8StringEncoding] : nil;
    NSString *first = [text componentsSeparatedByString:@"\n"].firstObject;
    return [first hasPrefix:@"Bloodflow "] ? [first substringFromIndex:10] : nil;
}

static NSString *promised_digest(NSData *list, NSString *version) {
    NSArray<NSString *> *lines = [signed_part(list) componentsSeparatedByString:@"\n"];
    if (!version || ![lines.firstObject isEqualToString:[@"Bloodflow " stringByAppendingString:version]]) return nil;
    for (NSString *line in lines)
        if (line.length > 66 && [[line substringFromIndex:66] isEqualToString:kImage]) return [line substringToIndex:64];
    return nil;
}

static NSData *kept_list(void) { return [NSData dataWithContentsOfFile:kept(kList)]; }

static BOOL is_kept(NSString *version) {
    NSString *digest = promised_digest(kept_list(), version);
    return digest && has_digest(kept(kImage), digest);
}

static int offer(Release *release) {
    if (!is_newer(release.version)) {
        clear_shelf();
        return say(@"none");
    }
    if (!can_fetch(release)) return say([@"manual " stringByAppendingString:release.version]);
    return say([is_kept(release.version) ? @"ready " : @"offer " stringByAppendingString:release.version]);
}

static int check(void) {
    NSInteger status = 0;
    Release *release = ask_feed(&status);
    return release ? offer(release) : 1;
}

static BOOL hdiutil(NSArray<NSString *> *args) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/hdiutil"];
    task.arguments = args;
    task.standardInput = task.standardOutput = task.standardError = NSFileHandle.fileHandleWithNullDevice;
    if (![task launchAndReturnError:NULL]) return NO;
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

// A helper that prepares a download and one that installs as the app quits may meet here. The lock lasts until this helper ends.
static BOOL take_turn(void) {
    int folder = open(shelf().fileSystemRepresentation, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    return folder >= 0 && flock(folder, LOCK_EX) == 0;
}

static BOOL unpack(NSString *image) {
    NSString *mount = kept(@"image");
    drop(staged_app());
    if ([NSFileManager.defaultManager fileExistsAtPath:mount]) hdiutil(@[@"detach", @"-quiet", @"-force", mount]);
    if (!hdiutil(@[@"attach", @"-quiet", @"-nobrowse", @"-readonly", @"-noautoopen", @"-mountpoint", mount, image])) return NO;
    BOOL good = [NSFileManager.defaultManager copyItemAtPath:[mount stringByAppendingPathComponent:kApp] toPath:staged_app() error:NULL];
    if (!hdiutil(@[@"detach", @"-quiet", mount])) hdiutil(@[@"detach", @"-quiet", @"-force", mount]);
    drop(mount);
    return good;
}

static BOOL prepare(NSString *image, NSString *version) { return unpack(image) && is_staged(version); }

static NSData *bring(Release *release) {
    NSInteger status = 0;
    NSData *list = read_page(download_of(release, kList), &status);
    NSString *digest = promised_digest(list, release.version);
    if (digest && carry(download_of(release, kImage), kept(kPart)) && has_digest(kept(kPart), digest)) return list;
    drop(kept(kPart));
    return nil;
}

static BOOL keep(NSData *list) {
    drop(kept(kTooNew));
    return rename(kept(kPart).fileSystemRepresentation, kept(kImage).fileSystemRepresentation) == 0 && [list writeToFile:kept(kList) atomically:YES];
}

static int put_off(NSString *version) {
    [too_new_note(version) writeToFile:kept(kTooNew) atomically:YES encoding:NSUTF8StringEncoding error:NULL];
    return say([@"manual " stringByAppendingString:version]);
}

// A version that waits already stays until this one is known to run here.
static int try_on(NSString *version, NSData *list) {
    BOOL good = prepare(kept(kPart), version), fits = good && runs_here(staged_app());
    drop(staged_app());
    if (fits && keep(list)) return say([@"ready " stringByAppendingString:version]);
    drop(kept(kPart));
    return good && !fits ? put_off(version) : 1;
}

static int fetch(void) {
    NSInteger status = 0;
    Release *release = ask_feed(&status);
    if (!is_newer(release.version) || !can_fetch(release)) return 1;
    if (is_kept(release.version)) return say([@"ready " stringByAppendingString:release.version]);
    NSData *list = bring(release);
    return list && take_turn() ? try_on(release.version, list) : 1;
}

static BOOL reopen_after(pid_t old, NSString *app) {
    NSString *pid = [NSString stringWithFormat:@"%d", old];
    const char *args[] = {"/bin/sh", "-c", kReopen.UTF8String, pid.UTF8String, app.fileSystemRepresentation, NULL};
    const char *env[] = {"PATH=/usr/bin:/bin", NULL};
    posix_spawn_file_actions_t files;
    posix_spawnattr_t traits;
    posix_spawn_file_actions_init(&files);
    posix_spawnattr_init(&traits);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_setflags(&traits, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT);
    pid_t child = 0;
    int rc = posix_spawn(&child, args[0], &files, &traits, (char *const *)args, (char *const *)env);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&traits);
    return rc == 0;
}

static BOOL swap(NSString *a, NSString *b) {
    return renamex_np(a.fileSystemRepresentation, b.fileSystemRepresentation, RENAME_SWAP) == 0;
}

// Unpacked again from the signed image, because nothing signs an app that waited in the cache.
static BOOL is_waiting(void) {
    if (!take_turn()) return NO;
    NSString *version = listed_version(kept_list());
    return is_newer(version) && can_replace() && is_kept(version) && prepare(kept(kImage), version) && runs_here(staged_app());
}

static int install(void) {
    pid_t old = getppid();
    NSString *app = app_path();
    if (!is_waiting() || !swap(app, staged_app())) return 1;
    if (reopen_after(old, app)) return say(@"done");
    swap(app, staged_app());
    return 1;
}

static int finish(void) {
    if (!is_waiting() || !swap(app_path(), staged_app())) return 1;
    clear_shelf();
    return say(@"done");
}

static int show_page(void) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/open"];
    task.arguments = @[kPage];
    return [task launchAndReturnError:NULL] ? 0 : 1;
}

static int run(NSString *verb) {
    if ([verb isEqualToString:@"check"]) return check();
    if ([verb isEqualToString:@"fetch"]) return fetch();
    if ([verb isEqualToString:@"install"]) return install();
    if ([verb isEqualToString:@"finish"]) return finish();
    return [verb isEqualToString:@"page"] ? show_page() : 2;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc == 2 && asked_by_bloodflow()) return run(@(argv[1]));
        fputs("bloodflow-update is started by bloodflow\n", stderr);
        return 2;
    }
}
