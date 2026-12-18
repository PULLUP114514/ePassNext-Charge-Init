// Exercise the production scanout and brightness ordering without opening devices.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <glob.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static int OpenDevice(const char *, int);
static int ListCards(const char *, int, void *, glob_t *);
static void ReleaseList(glob_t *);
static void *MapFrame(void *, size_t, int, int, int, off_t);
static int ReleaseFrame(void *, size_t);

#define open OpenDevice
#define glob ListCards
#define globfree ReleaseList
#define mmap MapFrame
#define munmap ReleaseFrame
#define drmModeGetResources MockResources
#define drmModeFreeResources FreeResources
#define drmModeGetConnector MockConnector
#define drmModeFreeConnector FreeConnector
#define drmModeConnectorGetPossibleCrtcs MockCrtcs
#define drmSetMaster MockMaster
#define drmDropMaster MockRelease
#define drmModeCreateDumbBuffer MockCreate
#define drmModeMapDumbBuffer MockMap
#define drmModeDestroyDumbBuffer MockDestroy
#define drmModeAddFB2 MockFramebuffer
#define drmModeCloseFB MockClose
#define drmModeSetCrtc MockCrtc
#define drmSetClientCap MockCap
#define drmModeGetPlaneResources MockPlanes
#define drmModeFreePlaneResources FreePlanes
#define drmModeGetPlane MockPlane
#define drmModeFreePlane FreePlane
#define drmModeSetPlane MockSetPlane
#define drmCrtcQueueSequence MockQueue
#define drmModePageFlip MockFlip
#include "display.c"

enum Case { Success, NoPanel, BadPitch, LowMemory, LostScan, WrongEvent, NoLight, LostFlip,
            Handoff, HandoffAfterFlip, WrongPlane, DisableFailed, LostHandoff };
enum { Stride = CHARGE_WIDTH * 4 + 32 };
static enum Case scenario;
static int events[2], led[2], native;
static int master, handles, maps, buffers, draws, front, lightOpens;
static int cap, planeLists, planeRefs, disables, handoffEvents;
static uint64_t now;
static uint32_t *pixels[3];
static char *cards[] = {"/dev/dri/card0", "/dev/dri/card13", NULL};

uint64_t NowMs(void) { return now; }
void WaitUntil(uint64_t deadline)
{
    assert(master && handoffEvents == 1 && !front && deadline > now);
    now = deadline;
}

static int ListCards(const char *pattern, int flags, void *unused, glob_t *list)
{
    assert(!strcmp(pattern, "/dev/dri/card[0-9]*") && !flags && !unused);
    list->gl_pathc = 2;
    list->gl_pathv = cards;
    return 0;
}

static void ReleaseList(glob_t *list) { assert(list->gl_pathv == cards); }

static int OpenDevice(const char *path, int flags)
{
    assert(flags & O_CLOEXEC);
    if (path == cards[0])
        return dup(events[0]);
    if (path == cards[1])
        return native = dup(events[0]);

    assert(!strcmp(path, BACKLIGHT_PATH) && front == 1 && !lightOpens++);
    // The queued scan event must already have been consumed.
    char byte;
    assert(read(events[0], &byte, 1) < 0 && errno == EAGAIN);
    if (scenario == NoLight)
        return -1;
    return dup(led[1]);
}

static uint32_t connectors[] = {7}, crtcs[] = {4, 88};
static drmModeRes resources = {
    .connectors = connectors, .count_connectors = 1, .crtcs = crtcs, .count_crtcs = 2
};
static drmModeModeInfo modes[] = {{.hdisplay=900, .vdisplay=1000},
    {.hdisplay=720, .vdisplay=1280, .htotal=814, .vtotal=1338, .clock=64000}};
static drmModeConnector connector;

drmModeRes *MockResources(int fd) { assert(fd >= 0); return &resources; }
void FreeResources(drmModeRes *r) { assert(r == &resources); }

drmModeConnector *MockConnector(int fd, uint32_t id)
{
    connector = (drmModeConnector) {
        .connector_id = id,
        .connector_type = fd == native ? DRM_MODE_CONNECTOR_DSI : DRM_MODE_CONNECTOR_VIRTUAL,
        .connection = scenario == NoPanel ? DRM_MODE_DISCONNECTED : DRM_MODE_CONNECTED,
        .modes = modes, .count_modes = 2
    };
    return &connector;
}

void FreeConnector(drmModeConnector *c) { assert(c == &connector); }

uint32_t MockCrtcs(int fd, const drmModeConnector *c)
{
    assert(fd == native && c->connector_id == 7);
    return 2; // Only the second CRTC can drive this connector.
}

int MockMaster(int fd) { assert(fd == native && !master); master = 1; return 0; }
int MockRelease(int fd) { assert(fd == native && master); master = 0; return 0; }

int MockCreate(int fd, uint32_t w, uint32_t h, uint32_t bpp, uint32_t flags,
               uint32_t *id, uint32_t *pitch, uint64_t *size)
{
    assert(fd == native && master && w == 720 && h == 1280 && bpp == 32 && !flags);
    *id = ++handles;
    *pitch = scenario == BadPitch ? 720 : Stride;
    *size = *pitch * h;
    return 0;
}

int MockMap(int fd, uint32_t id, uint64_t *offset)
{
    assert(fd == native);
    *offset = id;
    return 0;
}

int MockDestroy(int fd, uint32_t id)
{
    assert(fd == native && id && handles > 0);
    --handles;
    return 0;
}

static void *MapFrame(void *p, size_t n, int prot, int flags, int fd, off_t offset)
{
    assert(!p && n == Stride * 1280 && (prot & PROT_WRITE) && flags == MAP_SHARED);
    assert(fd == native && offset >= 1 && offset <= 2);
    if (scenario == LowMemory && offset == 2)
        return MAP_FAILED;
    ++maps;
    pixels[offset] = malloc(n);
    assert(pixels[offset]);
    return pixels[offset];
}

static int ReleaseFrame(void *p, size_t n)
{
    assert(n == Stride * 1280 && maps > 0);
    --maps;
    free(p);
    return 0;
}

int MockFramebuffer(int fd, uint32_t w, uint32_t h, uint32_t fmt, const uint32_t ids[4],
                    const uint32_t pitches[4], const uint32_t offsets[4], uint32_t *id, uint32_t f)
{
    assert(fd == native && w == 720 && h == 1280 && fmt == DRM_FORMAT_XRGB8888);
    assert(pitches[0] == Stride && !offsets[0] && !f);
    ++buffers;
    *id = ids[0];
    return 0;
}

int MockClose(int fd, uint32_t id)
{
    assert(fd == native && id && buffers > 0);
    if (scenario == Handoff || scenario == HandoffAfterFlip) {
        char byte;
        assert(master && !front && now >= 18 && handoffEvents == 1);
        assert(read(events[0], &byte, 1) < 0 && errno == EAGAIN);
    }
    --buffers;
    return 0;
}

void DrawChargeFrame(uint32_t *p, unsigned pitch, uint64_t ms, int pct, bool charging)
{
    assert(p == pixels[1 + (draws % 2)] && p != pixels[front] && pitch == Stride);
    assert(ms == (unsigned)draws * 33 && pct == 68 && charging);
    ++draws;
}

int MockCrtc(int fd, uint32_t crtc, uint32_t id, uint32_t x, uint32_t y,
             uint32_t *conn, int count, drmModeModeInfo *mode)
{
    assert(fd == native && crtc == 88 && id == 1 && !x && !y && *conn == 7 && count == 1);
    assert(mode->hdisplay == 720 && mode->vdisplay == 1280);
    assert(draws == 1 && !front && !lightOpens);
    front = id;
    return 0;
}

static int SendEvent(uint32_t type)
{
    struct drm_event_vblank e = { .base = { .type = type, .length = sizeof(e) } };
    assert(write(events[1], &e, sizeof(e)) == sizeof(e));
    return 0;
}

static uint32_t ids[] = {11, 52, 90};
static drmModePlaneRes planeList = {.planes = ids, .count_planes = 3};
static drmModePlane plane;

int MockCap(int fd, uint64_t capability, uint64_t value)
{
    assert(fd == native && master && front && !cap);
    ++cap;
    assert(capability == DRM_CLIENT_CAP_UNIVERSAL_PLANES && value == 1);
    return 0;
}

drmModePlaneRes *MockPlanes(int fd)
{
    assert(fd == native && cap && !planeLists);
    ++planeLists;
    return &planeList;
}

void FreePlanes(drmModePlaneRes *list)
{
    assert(list == &planeList && planeLists == 1 && !planeRefs);
    --planeLists;
}

drmModePlane *MockPlane(int fd, uint32_t id)
{
    assert(fd == native && planeLists && !planeRefs);
    ++planeRefs;
    /* Same CRTC with a foreign buffer, then our buffer on another CRTC. */
    plane = (drmModePlane){.plane_id = id, .crtc_id = id == 52 ? 4 : 88,
                         .fb_id = id == 11 || scenario == WrongPlane ? 77u : (uint32_t)front};
    return &plane;
}

void FreePlane(drmModePlane *p)
{
    assert(p == &plane && planeRefs == 1);
    --planeRefs;
}

int MockSetPlane(int fd, uint32_t id, uint32_t crtc, uint32_t fb, uint32_t flags,
                 int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t sx, uint32_t sy,
                 uint32_t sw, uint32_t sh)
{
    assert(fd == native && master && front && id == 90 && crtc == 88 && !disables);
    ++disables;
    assert(!fb && !flags && !x && !y && !w && !h && !sx && !sy && !sw && !sh);
    if (scenario == DisableFailed) {
        errno = EIO;
        return -1;
    }
    front = 0;
    return 0;
}

int MockQueue(int fd, uint32_t crtc, uint32_t flags, uint64_t n, uint64_t *queued, uint64_t user)
{
    assert(fd == native && master && crtc == 88);
    assert(flags == DRM_CRTC_SEQUENCE_RELATIVE && !queued && !user);
    if (n == 1) {
        assert(lightOpens == 1 && !front && disables == 1 && !handoffEvents);
        ++handoffEvents;
        if (scenario == HandoffAfterFlip)
            now += 21; /* No additional delay if a frame has already elapsed. */
        return scenario == LostHandoff ? 0 : SendEvent(DRM_EVENT_CRTC_SEQUENCE);
    }
    assert(n == 2 && front == 1 && !lightOpens);
    if (scenario == LostScan)
        return 0;
    return SendEvent(scenario == WrongEvent ? DRM_EVENT_VBLANK : DRM_EVENT_CRTC_SEQUENCE);
}

int MockFlip(int fd, uint32_t crtc, uint32_t id, uint32_t flags, void *user)
{
    assert(fd == native && lightOpens && crtc == 88 && (int)id != front);
    assert(flags == DRM_MODE_PAGE_FLIP_EVENT && !user);
    front = id;
    return scenario == LostFlip ? 0 : SendEvent(DRM_EVENT_FLIP_COMPLETE);
}

static void TestCase(enum Case test)
{
    assert(!pipe(events) && !pipe(led));
    scenario = test;
    native = -1;
    draws = lightOpens = front = 0;
    cap = disables = handoffEvents = 0;
    now = 0;
    assert(!fcntl(events[0], F_SETFL, O_NONBLOCK));
    assert(!fcntl(led[0], F_SETFL, O_NONBLOCK));
    ChargeDisplay *display = OpenDisplay();
    if (test == NoPanel || test == BadPitch || test == LowMemory) {
        assert(!display && !lightOpens);
    } else {
        assert(display && maps == 2 && handles == 2 && buffers == 2 && !lightOpens);
        assert(DisableChargePlane(display) == 0 && !cap);
        int ret = PresentChargeFrame(display, 0, 68, true);
        if (test == Success || test == LostFlip || test >= Handoff) {
            assert(ret == 0);
            char buf[5];
            assert(read(led[0], buf, sizeof(buf)) == 2 && !memcmp(buf, "5\n", 2));
            int frames = test == HandoffAfterFlip ? 2 : test >= Handoff ? 1 : 5;
            for (int i = 1; i < frames; ++i) {
                ret = PresentChargeFrame(display, i * 33, 68, true);
                if (test == LostFlip) {
                    assert(ret < 0 && errno == ETIMEDOUT);
                    break;
                }
                assert(ret == 0);
            }
            if (test >= Handoff) {
                ret = DisableChargePlane(display);
                assert(cap == 1);
                if (test == WrongPlane)
                    assert(ret < 0 && errno == ENOENT && !disables && !handoffEvents);
                else if (test == DisableFailed)
                    assert(ret < 0 && errno == EIO && disables == 1 && !handoffEvents);
                else if (test == LostHandoff)
                    assert(ret < 0 && errno == ETIMEDOUT && handoffEvents == 1);
                else
                    assert(ret == 0 && now == (test == Handoff ? 18 : 21));
            }
        } else {
            assert(ret < 0 && lightOpens == (test == NoLight));
            if (test == LostScan)
                assert(errno == ETIMEDOUT);
        }
    }
    CloseDisplay(display);
    assert(!planeLists && !planeRefs && cap == (test >= Handoff));
    assert(!maps && !buffers && !handles && !master);
    assert(fcntl(native, F_GETFD) == -1 && errno == EBADF);
    char byte;
    assert(read(led[0], &byte, 1) < 0 && errno == EAGAIN);
    close(events[0]);
    close(events[1]);
    close(led[0]);
    close(led[1]);
}

int main(void)
{
    for (int i = Success; i <= LostHandoff; ++i)
        TestCase((enum Case)i);
    puts("display OK");
    return 0;
}
