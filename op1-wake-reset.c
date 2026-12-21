#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_VID 0x3367 /* Endgame Gear */
#define DEFAULT_PID 0x1964 /* OP1 8k */

static int gVendorID = DEFAULT_VID;
static int gProductID = DEFAULT_PID;

static io_connect_t gRootPort = IO_OBJECT_NULL;
static IONotificationPortRef gNotifyPort = NULL;
static io_object_t gNotifier = IO_OBJECT_NULL;
static bool gSawSleep = false;
static CFRunLoopTimerRef gPendingTimer = NULL;

static void log_msg(const char *fmt, ...) {
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_now);

    printf("[%s] ", ts);
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
    fflush(stdout);
}

static bool is_screen_locked(void) {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) {
        return false;
    }
    bool locked = false;
    CFBooleanRef val = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
    if (val && CFGetTypeID(val) == CFBooleanGetTypeID()) {
        locked = CFBooleanGetValue(val);
    }
    CFRelease(session);
    return locked;
}

static int reset_device(const char *reason) {
    CFMutableDictionaryRef matching = IOServiceMatching(kIOUSBDeviceClassName);
    if (!matching) {
        log_msg("reset (%s): IOServiceMatching failed", reason);
        return 1;
    }

    CFNumberRef vidRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &gVendorID);
    CFNumberRef pidRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &gProductID);
    CFDictionarySetValue(matching, CFSTR(kUSBVendorID), vidRef);
    CFDictionarySetValue(matching, CFSTR(kUSBProductID), pidRef);
    CFRelease(vidRef);
    CFRelease(pidRef);

    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter);
    if (kr != KERN_SUCCESS) {
        log_msg("reset (%s): IOServiceGetMatchingServices failed: 0x%x", reason, kr);
        return 1;
    }

    int found = 0;
    int ok = 0;
    io_service_t usbDevice;
    while ((usbDevice = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        found++;
        IOCFPlugInInterface **plugIn = NULL;
        SInt32 score = 0;
        kr = IOCreatePlugInInterfaceForService(usbDevice, kIOUSBDeviceUserClientTypeID,
                                               kIOCFPlugInInterfaceID, &plugIn, &score);
        IOObjectRelease(usbDevice);
        if (kr != KERN_SUCCESS || !plugIn) {
            log_msg("reset (%s): IOCreatePlugInInterfaceForService failed: 0x%x", reason, kr);
            continue;
        }

        IOUSBDeviceInterface187 **dev = NULL;
        HRESULT res = (*plugIn)->QueryInterface(
            plugIn, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID187), (LPVOID *)&dev);
        (*plugIn)->Release(plugIn);
        if (res != 0 || !dev) {
            log_msg("reset (%s): QueryInterface failed: 0x%x", reason, (unsigned)res);
            continue;
        }

        UInt32 locID = 0;
        (*dev)->GetLocationID(dev, &locID);

        kr = (*dev)->USBDeviceOpen(dev);
        if (kr != KERN_SUCCESS) {
            kr = (*dev)->USBDeviceOpenSeize(dev);
        }

        if (kr == KERN_SUCCESS) {
            kr = (*dev)->USBDeviceReEnumerate(dev, 0);
            (*dev)->USBDeviceClose(dev);
            if (kr == KERN_SUCCESS) {
                log_msg("reset (%s): re-enumerated 0x%04x:0x%04x at 0x%08x",
                        reason, gVendorID, gProductID, (unsigned)locID);
                ok++;
            } else {
                log_msg("reset (%s): USBDeviceReEnumerate at 0x%08x failed: 0x%x",
                        reason, (unsigned)locID, kr);
            }
        } else {
            log_msg("reset (%s): open 0x%04x:0x%04x at 0x%08x failed: 0x%x",
                    reason, gVendorID, gProductID, (unsigned)locID, kr);
        }

        (*dev)->Release(dev);
    }

    IOObjectRelease(iter);
    if (found == 0) {
        log_msg("reset (%s): device 0x%04x:0x%04x not connected", reason, gVendorID, gProductID);
        return 2;
    }
    return ok > 0 ? 0 : 1;
}

static void cancel_pending_timer(void) {
    if (gPendingTimer) {
        CFRunLoopTimerInvalidate(gPendingTimer);
        CFRelease(gPendingTimer);
        gPendingTimer = NULL;
    }
}

static void schedule_reset(double delay_sec, bool require_unlocked, const char *reason) {
    cancel_pending_timer();

    gPendingTimer = CFRunLoopTimerCreateWithHandler(
        kCFAllocatorDefault,
        CFAbsoluteTimeGetCurrent() + delay_sec,
        0, 0, 0,
        ^(CFRunLoopTimerRef timer) {
            (void)timer;
            if (gPendingTimer) {
                CFRelease(gPendingTimer);
                gPendingTimer = NULL;
            }
            if (!gSawSleep) {
                return;
            }
            if (require_unlocked) {
                bool locked = is_screen_locked();
                bool display_asleep = CGDisplayIsAsleep(CGMainDisplayID());
                if (locked || display_asleep) {
                    log_msg("wake check: still locked=%d display_asleep=%d, waiting for unlock",
                            locked, display_asleep);
                    return;
                }
            }
            gSawSleep = false;
            reset_device(reason);
        });

    CFRunLoopAddTimer(CFRunLoopGetMain(), gPendingTimer, kCFRunLoopCommonModes);
}

static void power_callback(void *refCon, io_service_t service, natural_t messageType,
                           void *messageArgument) {
    (void)refCon;
    (void)service;
    switch (messageType) {
        case kIOMessageCanSystemSleep:
            IOAllowPowerChange(gRootPort, (long)messageArgument);
            break;

        case kIOMessageSystemWillSleep:
            gSawSleep = true;
            cancel_pending_timer();
            log_msg("system will sleep (armed reset for next unlock/wake)");
            IOAllowPowerChange(gRootPort, (long)messageArgument);
            break;

        case kIOMessageSystemHasPoweredOn:
            if (gSawSleep) {
                // If the Mac woke already unlocked (no lock screen), reset after 1.5s.
                // During DarkWake or while locked, defer to com.apple.screenIsUnlocked.
                schedule_reset(1.5, true, "wake-unlocked");
            }
            break;

        default:
            break;
    }
}

static void screen_unlocked_callback(CFNotificationCenterRef center, void *observer,
                                     CFNotificationName name, const void *object,
                                     CFDictionaryRef userInfo) {
    (void)center;
    (void)observer;
    (void)name;
    (void)object;
    (void)userInfo;

    if (!gSawSleep) {
        return;
    }
    log_msg("screen unlocked after sleep; scheduling reset in 0.5s");
    schedule_reset(0.5, false, "post-sleep-unlock");
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [--vid 0x3367] [--pid 0x1964] [--reset-now]\n",
            prog);
}

int main(int argc, char **argv) {
    bool reset_now = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--reset-now") == 0) {
            reset_now = true;
        } else if (strcmp(argv[i], "--vid") == 0 && i + 1 < argc) {
            gVendorID = (int)strtol(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "--pid") == 0 && i + 1 < argc) {
            gProductID = (int)strtol(argv[++i], NULL, 0);
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    if (reset_now) {
        return reset_device("manual");
    }

    gRootPort = IORegisterForSystemPower(NULL, &gNotifyPort, power_callback, &gNotifier);
    if (gRootPort == IO_OBJECT_NULL) {
        log_msg("IORegisterForSystemPower failed");
        return 1;
    }

    CFRunLoopAddSource(CFRunLoopGetMain(),
                       IONotificationPortGetRunLoopSource(gNotifyPort),
                       kCFRunLoopCommonModes);

    CFNotificationCenterAddObserver(
        CFNotificationCenterGetDistributedCenter(),
        NULL,
        screen_unlocked_callback,
        CFSTR("com.apple.screenIsUnlocked"),
        NULL,
        CFNotificationSuspensionBehaviorDeliverImmediately);

    log_msg("op1-wake-reset daemon started (watching VID=0x%04x PID=0x%04x)",
            gVendorID, gProductID);
    CFRunLoopRun();
    return 0;
}
