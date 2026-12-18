#define _POSIX_C_SOURCE 200809L

#include "display.h"
#include "animation.h"
#include "session.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#define BACKLIGHT_PATH "/sys/class/backlight/backlight/brightness"
#define FRAME_TIMEOUT_MS 250

typedef struct {
    uint32_t handle, pitch, id;
    uint64_t size;
    uint32_t *pixels;
} Frame;

struct ChargeDisplay {
    int fd;
    uint32_t connector, crtc;
    drmModeModeInfo mode;
    Frame frames[2];
    unsigned next;
    bool active;
};

int SetDisplayBrightness(unsigned level)
{
    char value[16];
    int len = snprintf(value, sizeof(value), "%u\n", level);
    int fd = open(BACKLIGHT_PATH, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t count;
    do {
        count = write(fd, value, (size_t)len);
    } while (count < 0 && errno == EINTR);
    if (count != len) {
        int error = count < 0 ? errno : EIO;
        close(fd);
        errno = error;
        return -1;
    }
    return close(fd);
}

static bool SelectPanel(ChargeDisplay *display, const drmModeRes *res,
                        const drmModeConnector *connector)
{
    if (connector->connector_type != DRM_MODE_CONNECTOR_DSI ||
        connector->connection != DRM_MODE_CONNECTED)
        return false;

    uint32_t mask = drmModeConnectorGetPossibleCrtcs(display->fd, connector);
    for (int i = 0; i < connector->count_modes; ++i) {
        const drmModeModeInfo *mode = &connector->modes[i];
        if (mode->hdisplay != CHARGE_WIDTH || mode->vdisplay != CHARGE_HEIGHT)
            continue;
        for (int j = 0; j < res->count_crtcs && j < 32; ++j) {
            if (mask & (1u << j)) {
                display->connector = connector->connector_id;
                display->crtc = res->crtcs[j];
                display->mode = *mode;
                return true;
            }
        }
    }
    return false;
}

static bool FindPanel(ChargeDisplay *display)
{
    drmModeRes *res = drmModeGetResources(display->fd);
    if (!res)
        return false;
    bool found = false;
    for (int i = 0; i < res->count_connectors && !found; ++i) {
        drmModeConnector *connector = drmModeGetConnector(display->fd, res->connectors[i]);
        if (connector) {
            found = SelectPanel(display, res, connector);
            drmModeFreeConnector(connector);
        }
    }
    drmModeFreeResources(res);
    return found;
}

static int CreateFrame(int fd, Frame *frame)
{
    uint64_t offset;
    if (drmModeCreateDumbBuffer(fd, CHARGE_WIDTH, CHARGE_HEIGHT, 32, 0,
                                &frame->handle, &frame->pitch, &frame->size) ||
        drmModeMapDumbBuffer(fd, frame->handle, &offset))
        return -1;
    if (frame->pitch < CHARGE_WIDTH * sizeof(uint32_t) || frame->pitch % sizeof(uint32_t) ||
        frame->size < (uint64_t)frame->pitch * CHARGE_HEIGHT || offset > INT64_MAX) {
        errno = EINVAL;
        return -1;
    }
    frame->pixels = mmap(NULL, frame->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)offset);
    if (frame->pixels == MAP_FAILED)
        return -1;
    uint32_t handles[4] = { frame->handle }, pitches[4] = { frame->pitch }, offsets[4] = { 0 };
    return drmModeAddFB2(fd, CHARGE_WIDTH, CHARGE_HEIGHT, DRM_FORMAT_XRGB8888,
                         handles, pitches, offsets, &frame->id, 0);
}

void CloseDisplay(ChargeDisplay *display)
{
    if (!display)
        return;
    for (unsigned i = 0; i < 2; ++i) {
        Frame *frame = &display->frames[i];
        if (frame->pixels && frame->pixels != MAP_FAILED)
            munmap(frame->pixels, frame->size);
        /* CLOSEFB releases our reference without switching off the CRTC. */
        if (frame->id)
            drmModeCloseFB(display->fd, frame->id);
        if (frame->handle)
            drmModeDestroyDumbBuffer(display->fd, frame->handle);
    }
    if (display->fd >= 0) {
        drmDropMaster(display->fd);
        close(display->fd);
    }
    free(display);
}

ChargeDisplay *OpenDisplay(void)
{
    ChargeDisplay *display = calloc(1, sizeof(*display));
    if (!display)
        return NULL;
    display->fd = -1;
    /* simpledrm may still occupy card0 while sun4i-drm registers. */
    glob_t cards = { 0 };
    if (!glob("/dev/dri/card[0-9]*", 0, NULL, &cards)) {
        for (size_t i = 0; i < cards.gl_pathc; ++i) {
            display->fd = open(cards.gl_pathv[i], O_RDWR | O_CLOEXEC | O_NONBLOCK);
            if (display->fd < 0)
                continue;
            if (FindPanel(display) && !drmSetMaster(display->fd))
                break;
            close(display->fd);
            display->fd = -1;
        }
    }
    globfree(&cards);
    if (display->fd < 0 || CreateFrame(display->fd, &display->frames[0]) ||
        CreateFrame(display->fd, &display->frames[1])) {
        int error = display->fd < 0 ? ENODEV : errno;
        CloseDisplay(display);
        errno = error;
        return NULL;
    }
    return display;
}

static int WaitFrameEvent(int fd, uint32_t type)
{
    /* This private fd has exactly one outstanding event at a time. */
    union {
        struct drm_event header;
        struct drm_event_vblank flip;
        struct drm_event_crtc_sequence sequence;
    } event;
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    uint64_t deadline = NowMs() + FRAME_TIMEOUT_MS;
    int remaining = FRAME_TIMEOUT_MS;
    while (remaining > 0) {
        int ready = poll(&pfd, 1, remaining);
        if (ready == 0)
            break;
        if (ready > 0) {
            if (!(pfd.revents & POLLIN)) {
                errno = EIO;
                return -1;
            }
            ssize_t len = read(fd, &event, sizeof(event));
            if (len >= 0) {
                if (len == sizeof(event) && event.header.length == len && event.header.type == type)
                    return 0;
                errno = EIO;
                return -1;
            }
        }
        if (errno != EINTR && errno != EAGAIN)
            return -1;
        uint64_t now = NowMs();
        remaining = now < deadline ? (int)(deadline - now) : 0;
    }
    errno = ETIMEDOUT;
    return -1;
}

static int WaitVBlanks(ChargeDisplay *display, unsigned count)
{
    if (drmCrtcQueueSequence(display->fd, display->crtc, DRM_CRTC_SEQUENCE_RELATIVE,
                             count, NULL, 0))
        return -1;
    return WaitFrameEvent(display->fd, DRM_EVENT_CRTC_SEQUENCE);
}

int DisableChargePlane(ChargeDisplay *display)
{
    if (!display->active)
        return 0;

    /* SetCrtc and PageFlip use the D1s primary plane (VI0). Match our
     * scanned buffer on this CRTC, independent of plane enumeration order. */
    int fd = display->fd;
    if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1))
        return -1;
    drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
    if (!planes)
        return -1;
    uint32_t front = display->frames[display->next ^ 1].id;
    uint32_t vi0 = 0;
    int error = ENOENT;
    for (uint32_t i = 0; i < planes->count_planes; ++i) {
        drmModePlane *plane = drmModeGetPlane(fd, planes->planes[i]);
        if (!plane) {
            error = errno;
            continue;
        }
        if (plane->crtc_id == display->crtc && plane->fb_id == front)
            vi0 = plane->plane_id;
        drmModeFreePlane(plane);
        if (vi0)
            break;
    }
    drmModeFreePlaneResources(planes);
    if (!vi0) {
        errno = error;
        return -1;
    }

    /* FB_ID 0 disables only VI0. Let a blank frame scan out before the
     * application can switch the channel from XRGB8888 to NV12. */
    if (drmModeSetPlane(fd, vi0, display->crtc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
        return -1;
    display->active = false;
    /* D1 can report both VBLANK and TRI_FINISH. An early event must not
     * shorten the handoff below one panel period (pixel clock in kHz). */
    const drmModeModeInfo *mode = &display->mode;
    uint64_t frameMs = mode->clock ?
        (uint64_t)mode->htotal * mode->vtotal / mode->clock + 1 : 0;
    uint64_t end = NowMs() + (frameMs <= FRAME_TIMEOUT_MS ? frameMs : 0);
    int ret = WaitVBlanks(display, 1);
    int saved = errno;
    if (NowMs() < end)
        WaitUntil(end);
    errno = saved;
    return ret;
}

int PresentChargeFrame(ChargeDisplay *display, uint64_t elapsed_ms, int percent, bool charging)
{
    Frame *frame = &display->frames[display->next];
    DrawChargeFrame(frame->pixels, frame->pitch, elapsed_ms, percent, charging);

    if (!display->active) {
        /* The initial modeset stages a populated VI0 before enabling DSI.
         * Wait two more vblanks for a full scan after the mixer latches it. */
        if (drmModeSetCrtc(display->fd, display->crtc, frame->id, 0, 0,
                           &display->connector, 1, &display->mode) ||
            WaitVBlanks(display, 2) ||
            SetDisplayBrightness(CHARGE_DEFAULT_BRIGHTNESS))
            return -1;
        display->active = true;
    } else if (drmModePageFlip(display->fd, display->crtc, frame->id,
                               DRM_MODE_PAGE_FLIP_EVENT, NULL) ||
               WaitFrameEvent(display->fd, DRM_EVENT_FLIP_COMPLETE)) {
        return -1;
    }
    display->next ^= 1;
    return 0;
}
