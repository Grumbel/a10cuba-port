/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* OpenXR runs in the native SDL host. The game can take several refresh
 * intervals to produce a new pair, so reproject the last pair on every
 * headset frame and draw the instruments with the latest pose. The session
 * can be opened and closed at any time while the game runs. */
#include "vr.h"
#include "vr_wear.h"
#include "vr_math.h"
#include "screen_tiers.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <EGL/egl.h>
#define XR_USE_PLATFORM_XLIB
#define XR_USE_PLATFORM_EGL
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr_platform.h>

struct eye_target {
    XrSwapchain chain;
    XrSwapchainImageOpenGLKHR *images;
    int w, h;
};

static struct {
    SDL_Window *window;
    SDL_GLContext context;
    GlView *flight;
    GLuint depth;
    int depth_w, depth_h;
    GLuint smooth, smooth_colour, smooth_depth;     /* a framebuffer with SAMPLES */
    int smooth_w, smooth_h, samples;
    GLenum smooth_format;
    enum vr_mirror mirror;
    XrInstance instance;
    XrSystemId system;
    int64_t format;
    int resize_events, resize_pending;
    Uint64 next_size_check;
    XrSession session;
    XrSpace space;
    XrEnvironmentBlendMode blend;
    struct eye_target targets[2];
    XrView views[2];
    struct vr_seat seat; /* Identity in OpenXR LOCAL space until Ctrl+R. */
    struct vr_mailbox *box;
    struct vr_eye rendered[2], current[2];
    int running, recenter_requested, sim, ready;
    int scene;      /* it takes the place of the world pictures */
    int panel_width, panel_height, panel_top, panel_focal, art_width, art_height;
    int for_cockpit;            /* what the last pair was asked for */
    bool has_art;               /* the pictures of the panel and of the marks over the view */
    GLuint tv;                  /* the small screen, for a flat panel without that */
    bool has_tv;
    float tv_place[4], tv_corner;
    int presence, present, visible; /* XR_EXT_user_presence, session state */
    int worn, shown;
    int smooth_edges;
    float dialog_aspect;
    GLuint fbo, world[2], panel, overlay, dialog, menu[VR_MENU_COUNT], preview;
    unsigned revision[VR_MENU_COUNT];   /* of the menu textures, 0: empty */
    SDL_Surface *pair;
} vr;

/* SteamVR takes errors left in the context for its own and drops images. */
static void forget_errors(void)
{
    for (int i = 0; i < 64 && glGetError() != GL_NO_ERROR; ++i) {}
}

static int xr_ok(XrResult result, const char *call)
{
    if (XR_SUCCEEDED(result)) return 1;
    if (result == XR_ERROR_FORM_FACTOR_UNAVAILABLE || result == XR_ERROR_FORM_FACTOR_UNSUPPORTED)
        return SDL_SetError("No headset is connected");
    if (result == XR_ERROR_INSTANCE_LOST || result == XR_ERROR_SESSION_LOST ||
        result == XR_ERROR_RUNTIME_UNAVAILABLE)
        return SDL_SetError("The headset has ended");
    if (!vr.instance)
        return SDL_SetError("No OpenXR runtime answers (%d). Start SteamVR first", result);
    char reason[XR_MAX_RESULT_STRING_SIZE] = "";
    if (vr.instance) xrResultToString(vr.instance, result, reason);
    return SDL_SetError("OpenXR error %d %s in %s", result, reason, call);
}

#define CHECK_XR(call) do { if (!xr_ok((call), #call)) return 0; } while (0)

static int graphics_binding(XrGraphicsBindingOpenGLXlibKHR *glx, XrGraphicsBindingEGLMNDX *egl)
{
    if ((glx->glxContext = glXGetCurrentContext())) {
        Display *d = glx->xDisplay = glXGetCurrentDisplay();
        glx->glxDrawable = glXGetCurrentDrawable();
        int id, screen, n;
        if (glXQueryContext(d, glx->glxContext, GLX_FBCONFIG_ID, &id) ||
            glXQueryContext(d, glx->glxContext, GLX_SCREEN, &screen))
            return SDL_SetError("Cannot query GLX context");
        int attrs[] = {GLX_FBCONFIG_ID, id, None};
        GLXFBConfig *list = glXChooseFBConfig(d, screen, attrs, &n);
        if (!list || !n) return SDL_SetError("Cannot find GLX framebuffer config");
        glx->glxFBConfig = list[0];
        XVisualInfo *info = glXGetVisualFromFBConfig(d, list[0]);
        XFree(list);
        if (!info) return SDL_SetError("Cannot find GLX visual");
        glx->visualid = info->visualid;
        XFree(info);
        return 1;
    }
    egl->display = eglGetCurrentDisplay();
    egl->context = eglGetCurrentContext();
    egl->getProcAddress = (PFN_xrEglGetProcAddressMNDX)eglGetProcAddress;
    EGLint id, n;
    if (!eglQueryContext(egl->display, egl->context, EGL_CONFIG_ID, &id))
        return SDL_SetError("OpenXR requires a GLX or EGL context");
    const EGLint attrs[] = {EGL_CONFIG_ID, id, EGL_NONE};
    if (!eglChooseConfig(egl->display, attrs, &egl->config, 1, &n) || !n)
        return SDL_SetError("Cannot find EGL framebuffer config");
    return 1;
}

static int create_target(struct eye_target *eye, XrViewConfigurationView config, int64_t format)
{
    eye->w = config.recommendedImageRectWidth;
    eye->h = config.recommendedImageRectHeight;
    XrSwapchainCreateInfo ci = {
        .type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
        .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                      XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT,
        .format = format, .width = eye->w, .height = eye->h, .sampleCount = 1,
        .faceCount = 1, .arraySize = 1, .mipCount = 1
    };
    CHECK_XR(xrCreateSwapchain(vr.session, &ci, &eye->chain));
    uint32_t n;
    CHECK_XR(xrEnumerateSwapchainImages(eye->chain, 0, &n, NULL));
    eye->images = calloc(n, sizeof *eye->images);
    if (!eye->images) return SDL_OutOfMemory();
    for (uint32_t i = 0; i < n; ++i) eye->images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR;
    CHECK_XR(xrEnumerateSwapchainImages(eye->chain, n, &n,
                                       (XrSwapchainImageBaseHeader *)eye->images));
    return 1;
}

static void destroy_target(struct eye_target *eye)
{
    if (eye->chain) xrDestroySwapchain(eye->chain);
    free(eye->images);
}

static int refresh_targets(void)
{
    XrViewConfigurationView config[2] = {
        {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}, {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}
    };
    uint32_t count;
    CHECK_XR(xrEnumerateViewConfigurationViews(vr.instance, vr.system,
             XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, config));
    if (count != 2) return SDL_SetError("OpenXR headset needs two views");
    if (config[0].recommendedImageRectWidth == (uint32_t)vr.targets[0].w &&
        config[0].recommendedImageRectHeight == (uint32_t)vr.targets[0].h &&
        config[1].recommendedImageRectWidth == (uint32_t)vr.targets[1].w &&
        config[1].recommendedImageRectHeight == (uint32_t)vr.targets[1].h)
        return 1;

    /* Only switch once both eyes are usable. The previous pair remains
     * available if a supersampling setting exceeds the GPU budget. */
    struct eye_target next[2] = {0};
    for (int i = 0; i < 2; ++i) {
        if (!create_target(&next[i], config[i], vr.format)) {
            destroy_target(&next[0]);
            destroy_target(&next[1]);
            return 0;
        }
    }
    for (int i = 0; i < 2; ++i) {
        destroy_target(&vr.targets[i]);
        vr.targets[i] = next[i];
    }
    fprintf(stderr, "OpenXR eye targets: %dx%d and %dx%d\n",
            next[0].w, next[0].h, next[1].w, next[1].h);
    return 1;
}

static int supports(const char *name)
{
    uint32_t count;
    if (XR_FAILED(xrEnumerateInstanceExtensionProperties(NULL, 0, &count, NULL))) return 0;
    XrExtensionProperties *props = calloc(count, sizeof *props);
    if (!props) return 0;
    for (uint32_t i = 0; i < count; ++i) props[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    int supported = 0;
    if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(NULL, count, &count, props))) {
        for (uint32_t i = 0; i < count; ++i)
            if (!strcmp(props[i].extensionName, name)) supported = 1;
    }
    free(props);
    return supported;
}

static int start_runtime(void)
{
    /* SteamVR loads libraries by soname. Resolve them from the host's Nix RUNPATH. */
    const char *libs[] = {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"};
    for (unsigned i = 0; i < sizeof libs / sizeof libs[0]; ++i)
        dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);

    XrGraphicsBindingOpenGLXlibKHR glx = {.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR};
    XrGraphicsBindingEGLMNDX egl = {.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX};
    if (!graphics_binding(&glx, &egl)) return 0;
    const char *extensions[4] = {XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
    uint32_t enabled = 1;
    if (!glx.glxContext) extensions[enabled++] = XR_MNDX_EGL_ENABLE_EXTENSION_NAME;
    vr.presence = supports(XR_EXT_USER_PRESENCE_EXTENSION_NAME);
    if (vr.presence) extensions[enabled++] = XR_EXT_USER_PRESENCE_EXTENSION_NAME;
#ifdef XR_EXT_view_configuration_views_change
    vr.resize_events = supports(XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME);
    if (vr.resize_events) extensions[enabled++] = XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME;
#endif
    XrInstanceCreateInfo ci = {
        .type = XR_TYPE_INSTANCE_CREATE_INFO,
        .applicationInfo = {.applicationName = "A-10 Cuba!", .apiVersion = XR_API_VERSION_1_0},
        .enabledExtensionCount = enabled, .enabledExtensionNames = extensions
    };
    XrResult result = xrCreateInstance(&ci, &vr.instance);
    if (result == XR_ERROR_EXTENSION_NOT_PRESENT && !glx.glxContext)
        return SDL_SetError("The OpenXR runtime is too old for this window (XR_MNDX_egl_enable). Update it");
    if (!xr_ok(result, "xrCreateInstance")) return 0;
    XrSystemGetInfo info = {.type = XR_TYPE_SYSTEM_GET_INFO,
                            .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    CHECK_XR(xrGetSystem(vr.instance, &info, &vr.system));
    if (vr.presence) {
        XrSystemUserPresencePropertiesEXT presence = {
            .type = XR_TYPE_SYSTEM_USER_PRESENCE_PROPERTIES_EXT};
        XrSystemProperties system = {.type = XR_TYPE_SYSTEM_PROPERTIES, .next = &presence};
        CHECK_XR(xrGetSystemProperties(vr.instance, vr.system, &system));
        vr.presence = presence.supportsUserPresence;
        vr.present = 1;
    }
    PFN_xrGetOpenGLGraphicsRequirementsKHR requirements;
    CHECK_XR(xrGetInstanceProcAddr(vr.instance, "xrGetOpenGLGraphicsRequirementsKHR",
                                   (PFN_xrVoidFunction *)&requirements));
    XrGraphicsRequirementsOpenGLKHR req = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
    CHECK_XR(requirements(vr.instance, vr.system, &req));
    GLint major, minor;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (XR_MAKE_VERSION(major, minor, 0) < req.minApiVersionSupported)
        return SDL_SetError("OpenXR needs OpenGL %u.%u, context has %d.%d",
                            XR_VERSION_MAJOR(req.minApiVersionSupported),
                            XR_VERSION_MINOR(req.minApiVersionSupported), major, minor);
    uint32_t n;
    XrViewConfigurationType stereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrEnvironmentBlendMode modes[3];
    CHECK_XR(xrEnumerateEnvironmentBlendModes(vr.instance, vr.system, stereo, 3, &n, modes));
    if (!n) return SDL_SetError("Missing OpenXR environment blend mode");
    vr.blend = modes[0];
    XrSessionCreateInfo session = {.type = XR_TYPE_SESSION_CREATE_INFO, .systemId = vr.system,
                                   .next = glx.glxContext ? (const void *)&glx : (const void *)&egl};
    forget_errors();
    CHECK_XR(xrCreateSession(vr.instance, &session, &vr.session));
    XrReferenceSpaceCreateInfo space = {.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
        .referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL, .poseInReferenceSpace.orientation.w = 1};
    CHECK_XR(xrCreateReferenceSpace(vr.session, &space, &vr.space));
    CHECK_XR(xrEnumerateSwapchainFormats(vr.session, 0, &n, NULL));
    int64_t *formats = calloc(n, sizeof *formats), format = 0;
    if (!formats) return SDL_OutOfMemory();
    result = xrEnumerateSwapchainFormats(vr.session, n, &n, formats);
    if (XR_SUCCEEDED(result)) {
        for (uint32_t i = 0; i < n; ++i)
            if (formats[i] == GL_SRGB8_ALPHA8 || (!format && formats[i] == GL_RGBA8))
                format = formats[i];
    }
    free(formats);
    if (!xr_ok(result, "xrEnumerateSwapchainFormats")) return 0;
    if (!format) return SDL_SetError("No OpenXR RGBA8 swapchain format");
    vr.format = format;
    vr.next_size_check = SDL_GetTicks() + 2000;
    XrInstanceProperties runtime = {.type = XR_TYPE_INSTANCE_PROPERTIES};
    CHECK_XR(xrGetInstanceProperties(vr.instance, &runtime));
    if (strstr(runtime.runtimeName, "SteamVR")) vr_wear_start();
    fprintf(stderr, "OpenXR: %s\n", runtime.runtimeName);
    fprintf(stderr, "OpenXR via %s, resolution changes via %s\n", glx.glxContext ? "GLX" : "EGL",
            vr.resize_events ? "XR_EXT_view_configuration_views_change" : "periodic checks");
    return refresh_targets();
}

static int simulate(const char *angles)
{
    float yaw, pitch, roll;
    int consumed = 0, end = 0;
    unsigned w = 864, h = 864;
    if (sscanf(angles, "%f,%f,%f%n", &yaw, &pitch, &roll, &consumed) != 3 ||
        !isfinite(yaw) || !isfinite(pitch) || !isfinite(roll))
        return SDL_SetError("--vr-sim expects yaw,pitch,roll[,WxH][@right,up,back]");
    /* Where the head is, in cm to the right, up and back. */
    float at[3] = {0};
    char size[16];
    const char *place = strchr(angles, '@');
    if (place && (sscanf(place + 1, "%f,%f,%f%n", &at[0], &at[1], &at[2], &end) != 3 || place[1 + end] ||
                  !(fabsf(at[0]) <= 100 && fabsf(at[1]) <= 100 && fabsf(at[2]) <= 100)))
        return SDL_SetError("--vr-sim expects @right,up,back in cm");
    SDL_strlcpy(size, angles + consumed, sizeof size);
    if (strchr(size, '@')) *strchr(size, '@') = 0;
    if (*size && (*size != ',' || strlen(size + 1) > 9 || !a10_screen_parse(size + 1, &w, &h) ||
                  !w || !h || w > VR_MAX_SIZE || h > VR_MAX_SIZE))
        return SDL_SetError("Invalid --vr-sim eye size (maximum %dx%d)", VR_MAX_SIZE, VR_MAX_SIZE);
    const float half_degree = 0.00872664626f;
    float sy = sinf(-yaw*half_degree), cy = cosf(-yaw*half_degree);
    float sp = sinf(pitch*half_degree), cp = cosf(pitch*half_degree);
    float sr = sinf(-roll*half_degree), cr = cosf(-roll*half_degree);
    XrQuaternionf q = {cy*sp*cr + sy*cp*sr, sy*cp*cr - cy*sp*sr,
                       cy*cp*sr - sy*sp*cr, cy*cp*cr + sy*sp*sr};
    for (int i = 0; i < 2; ++i) {
        float x = i ? .032f : -.032f;
        vr.targets[i].w = w;
        vr.targets[i].h = h;
        vr.views[i].pose.orientation = q;
        vr.views[i].pose.position = (XrVector3f){
            x*(1-2*(q.y*q.y+q.z*q.z)) + at[0]/100, 2*x*(q.x*q.y+q.w*q.z) + at[1]/100,
            2*x*(q.x*q.z-q.w*q.y) + at[2]/100
        };
        float vertical = atanf((float)h / w);
        vr.views[i].fov = (XrFovf){-.78539816f, .78539816f, vertical, -vertical};
    }
    vr.sim = vr.running = vr.worn = 1;
    return 1;
}

static void upload(GLuint texture, int w, int h, const void *pixels);

int vr_open(SDL_Window *window, struct vr_mailbox *mailbox, const char *simulation, GlView *flight)
{
    if (!flight) return SDL_SetError("The headset needs OpenGL 3.3");
    memset(&vr, 0, sizeof vr);
    vr.window = window;
    vr.box = mailbox;
    for (int i = 0; i < 2; ++i) vr.views[i].type = XR_TYPE_VIEW;
    vr.flight = flight;
    vr.context = gl_view_context(flight);
    /* A pair left from an earlier session has old poses. */
    unsigned stale = VR_READY;
    __atomic_compare_exchange_n(&mailbox->state, &stale, VR_IDLE, 0,
                                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    if (!SDL_GL_MakeCurrent(window, vr.context)) return 0;
    if (simulation ? !simulate(simulation) : !start_runtime()) {
        /* Closing may reach SDL. Keep the reason. */
        char reason[256];
        SDL_strlcpy(reason, SDL_GetError(), sizeof reason);
        vr_close();
        return SDL_SetError("%s", reason);
    }
    glGenRenderbuffers(1, &vr.depth);
    glGenFramebuffers(1, &vr.fbo);
    glGenRenderbuffers(1, &vr.smooth_colour);
    glGenRenderbuffers(1, &vr.smooth_depth);
    glGenFramebuffers(1, &vr.smooth);
    glGenTextures(2, vr.world);
    glGenTextures(1, &vr.panel);
    glGenTextures(1, &vr.overlay);
    glGenTextures(1, &vr.dialog);
    glGenTextures(VR_MENU_COUNT, vr.menu);
    glGenTextures(1, &vr.preview);
    if (vr.sim) upload(vr.preview, vr.targets[0].w, vr.targets[0].h, NULL);
    return 1;
}

int vr_worn(void)
{
    return vr.worn;
}

int vr_shown(void)
{
    return vr.shown;
}

int vr_has_scene(void)
{
    /* The runner has not yet answered that the cockpit is another one. */
    bool waits = vr.ready && vr.panel_focal && vr.box->want_cockpit != vr.for_cockpit &&
                 __atomic_load_n(&vr.box->state, __ATOMIC_ACQUIRE) == VR_REQUEST;
    return vr.ready && !waits;
}

void vr_forget_scene(void)
{
    vr.ready = 0;
}

void vr_recenter(void)
{
    vr.recenter_requested = 1;
}

void vr_set_smooth(int on)
{
    vr.smooth_edges = on;
}

void vr_set_mirror(enum vr_mirror mode)
{
    vr.mirror = mode;
}

static void upload(GLuint texture, int w, int h, const void *pixels)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

static void update_art(int w, int h, const uint32_t palette[256])
{
    static uint32_t panel[VR_WIDTH * VR_PANEL_HEIGHT], overlay[VR_WIDTH * VR_PANEL_HEIGHT];
    if (w != vr.art_width || h != vr.art_height) {
        upload(vr.panel, w, h, NULL);
        upload(vr.overlay, w, h, NULL);
        vr.art_width = w;
        vr.art_height = h;
    }
    const uint32_t glass = vr.scene && gl_flight_infrared(vr.flight) ? 0 : 0x20000000u;
    for (int i = 0; i < w * h; ++i) {
        uint32_t color = palette[vr.box->panel[i]] | 0xff000000u;
        unsigned mask = vr.box->mask[i];
        overlay[i] = mask == LIVE_OVERLAY ? color : 0;
        panel[i] = mask == LIVE_PANEL ? color : mask == LIVE_GLASS ? glass : 0;
    }
    glBindTexture(GL_TEXTURE_2D, vr.panel);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, panel);
    if (vr.scene) {
        /* Small marks would flicker. */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, -.5f);
        glGenerateMipmap(GL_TEXTURE_2D);
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, vr.overlay);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, overlay);
}

static void update_panel(void)
{
    int w = vr.box->panel_width, h = vr.box->panel_height;
    if (w <= 0 || h <= 0 || w > VR_WIDTH || h > VR_PANEL_HEIGHT) {
        vr.panel_focal = 0;
        return;
    }
    vr.panel_width = w;
    vr.panel_height = h;
    uint32_t palette[256];
    memcpy(palette, vr.box->palette, sizeof palette);
    vr.has_art = !vr.box->panel_left_out;
    if (vr.has_art) update_art(w, h, palette);
    if (vr.scene) {
        GlPanel to = {.width = w, .height = h, .top = vr.panel_top,
                      .focal = vr.panel_focal, .glass = vr.box->panel_glass != 0,
                      .needles = vr.box->needles, .needle_colour = palette[0xc0],
                      .switches = vr.box->switches, .horizon = vr.box->horizon,
                      .drums = vr.box->drums, .controls = vr.box->controls,
                      .lamps = &vr.box->lamps, .contacts = vr.box->contacts,
                      .contact_colour = {palette[RADAR_CONTACT], palette[RADAR_FIRED]},
                      .sky = palette[0xe0], .ground = palette[0xe4],
                      .needle_count = SDL_clamp(vr.box->needle_count, 0, VR_NEEDLES)};
        gl_flight_panel(vr.flight, &to);
    }
}

/* One depth buffer serves both eyes and their world pictures, even when the
 * runtime recommends different sizes. */
static void attach_depth(int w, int h)
{
    if (w > vr.depth_w || h > vr.depth_h) {
        vr.depth_w = SDL_max(w, vr.depth_w);
        vr.depth_h = SDL_max(h, vr.depth_h);
        glBindRenderbuffer(GL_RENDERBUFFER, vr.depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, vr.depth_w, vr.depth_h);
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, vr.depth);
}

/* Draw into a buffer with several samples in each pixel until resolve(). It
 * has the format of the image, which the copy requires. */
static int bind_smooth(int w, int h, GLenum format)
{
    glBindFramebuffer(GL_FRAMEBUFFER, vr.smooth);
    if (w > vr.smooth_w || h > vr.smooth_h || format != vr.smooth_format) {
        GLint most = 0;
        glGetIntegerv(GL_MAX_SAMPLES, &most);
        vr.samples = SDL_min(4, most);
        vr.smooth_w = SDL_max(w, vr.smooth_w);
        vr.smooth_h = SDL_max(h, vr.smooth_h);
        vr.smooth_format = format;
        const GLuint buffers[2] = {vr.smooth_colour, vr.smooth_depth};
        for (int i = 0; i < 2; ++i) {
            glBindRenderbuffer(GL_RENDERBUFFER, buffers[i]);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, vr.samples,
                                             i ? GL_DEPTH24_STENCIL8 : format, vr.smooth_w, vr.smooth_h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, i ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT0,
                                      GL_RENDERBUFFER, buffers[i]);
        }
        if (vr.samples < 2 || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "Headset: no buffer for smooth edges\n");
            vr.samples = 0;
        }
        forget_errors();
    }
    if (!vr.samples) glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
    return vr.samples > 0;
}

static void resolve(int w, int h)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, vr.smooth);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, vr.fbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
}

/* Both polygon and span streams draw into the same eye textures. Row
 * zero maps to texture coordinate v=0 for the late projection pass. */
static int draw_world(int index, int scene)
{
    const struct vr_eye *eye = &vr.box->eyes[index];
    unsigned words = vr.box->live_count[index];
    if (words && !vr.flight) return SDL_SetError("Unexpected VR polygon stream");
    const struct vr_eye *last = &vr.rendered[index];
    int resized = last->width != eye->width || last->height != eye->height;
    if (resized || scene != vr.scene) {
        if (!scene) upload(vr.world[index], eye->width, eye->height, NULL);
        fprintf(stderr, "VR eye %d: %dx%d world, %dx%d output (%s)\n", index,
                eye->width, eye->height, vr.targets[index].w, vr.targets[index].h,
                scene ? "scene" : words ? "OpenGL polygons" : "spans");
    }
    if (scene) return 1;
    glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, vr.world[index], 0);
    if (words) attach_depth(eye->width, eye->height);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return SDL_SetError("Cannot allocate VR eye texture");
    glDisable(GL_FRAMEBUFFER_SRGB);
    if (words) {
        int ok = gl_flight_eye(
            vr.flight, eye->width, eye->height, vr.box->palette,
            vr.box->world[index].words, words) == 0;
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return ok;
    }
    /* The DLL has already resolved visibility in the span path. Draw
     * each visible run as a one-row rectangle. */
    const unsigned *span = vr.box->world[index].spans;
    const unsigned *end = span + VR_SPAN_WORDS;
    glViewport(0, 0, eye->width, eye->height);
    glDisable(GL_TEXTURE_2D);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, eye->width, 0, eye->height, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    struct vertex { short x, y; uint32_t color; };
    static struct vertex batch[4 * 8192];
    uint32_t palette[256];
    memcpy(palette, vr.box->palette, sizeof palette);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_SHORT, sizeof *batch, &batch[0].x);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof *batch, &batch[0].color);
    int used = 0, ok = 1;
    for (int y = 0; y < eye->height; ++y) {
        if (span == end) { ok = 0; break; }
        unsigned count = *span++;
        if (count > (unsigned)(end - span)) { ok = 0; break; }
        int x = 0;
        while (count--) {
            unsigned run = *span++;
            int right = run >> 16;
            if (right == x) continue;
            if (right < x || right > eye->width) { ok = 0; break; }
            uint32_t color = palette[run & 255] | 0xff000000u;
            batch[used++] = (struct vertex){x, y, color};
            batch[used++] = (struct vertex){right, y, color};
            batch[used++] = (struct vertex){right, y+1, color};
            batch[used++] = (struct vertex){x, y+1, color};
            x = right;
            if (used == sizeof batch / sizeof *batch) {
                glDrawArrays(GL_QUADS, 0, used);
                used = 0;
            }
        }
        if (!ok || x != eye->width) { ok = 0; break; }
    }
    if (used) glDrawArrays(GL_QUADS, 0, used);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glColor4f(1, 1, 1, 1);
    glEnable(GL_TEXTURE_2D);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) return SDL_SetError("Invalid VR scanline in eye %d", index);
    return 1;
}

static int update_views(void)
{
    if (vr.flight) {
        gl_flight_scene_now(vr.flight);
        vr.has_tv = gl_flight_has_scene(vr.flight) && gl_flight_tv(vr.flight, &vr.tv, vr.tv_place, &vr.tv_corner);
    }
    struct vr_mailbox *box = vr.box;
    if (vr.recenter_requested) {
        vr_center(&vr.seat, vr.views);
        vr.recenter_requested = 0;
    }
    for (int i = 0; i < 2; ++i) {
        vr_camera(&vr.seat, &vr.views[i], &vr.current[i]);
        if (!vr_projection(vr.views[i].fov, vr.targets[i].w, vr.targets[i].h, &vr.current[i]))
            return SDL_SetError("Unsupported VR projection for eye %d", i);
    }

    unsigned state = __atomic_load_n(&box->state, __ATOMIC_ACQUIRE);
    if (state == VR_READY) {
        int scene = vr.flight && gl_flight_has_scene(vr.flight) &&
                    (box->left_out || (box->live_count[0] && box->live_count[1]));
        /* Without a scene ask for the pictures below. */
        if (scene || !box->left_out) {
            if (!draw_world(0, scene) || !draw_world(1, scene)) return 0;
            vr.scene = scene;
            memcpy(vr.rendered, box->eyes, sizeof vr.rendered);
            vr.panel_top = box->panel_top;
            vr.panel_focal = box->panel_focal;
            vr.for_cockpit = box->want_cockpit;
            if (vr.panel_focal) update_panel();
            vr.ready = 1;
        }
    } else if (state == VR_BUSY || (state == VR_REQUEST && !vr_claim(box))) {
        return 1;
    }
    memcpy(box->eyes, vr.current, sizeof box->eyes);
    box->want_scene = vr.flight && gl_flight_has_scene(vr.flight);
    box->want_cockpit = vr.ready && vr.scene && gl_flight_has_cockpit(vr.flight);
    __atomic_store_n(&box->state, VR_REQUEST, __ATOMIC_RELEASE);
    return 1;
}

static void quad(GLuint texture, float width, float top, float height, float z)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(-width/2, top, z);
    glTexCoord2f(1, 0); glVertex3f( width/2, top, z);
    glTexCoord2f(1, 1); glVertex3f( width/2, top-height, z);
    glTexCoord2f(0, 1); glVertex3f(-width/2, top-height, z);
    glEnd();
}

/* The small screen of the flat panel, whose pixels are SCALE large. */
static void draw_tv(float scale)
{
    const float n = vr.tv_corner, w = vr.tv_place[2], h = vr.tv_place[3];
    const float at[8][2] = {{n, 0}, {w-n, 0}, {w, n}, {w, h-n}, {w-n, h}, {n, h}, {0, h-n}, {0, n}};
    glBindTexture(GL_TEXTURE_2D, vr.tv);
    glBegin(GL_TRIANGLE_FAN);
    for (int i = 0; i < 8; ++i) {
        glTexCoord2f(at[i][0] / w, 1 - at[i][1] / h);
        glVertex3f((vr.tv_place[0] + at[i][0]) * scale, (vr.panel_top - vr.tv_place[1] - at[i][1]) * scale, .75f);
    }
    glEnd();
}

/* Copy from the completed eye before returning it to OpenXR. Fit the
 * selected eyes to the window at equal height, preserving each aspect. */
static void mirror_eye(int i)
{
    if (!(vr.mirror & (1 << i))) return;
    int w, h;
    if (!SDL_GetWindowSizeInPixels(vr.window, &w, &h) || w <= 0 || h <= 0) return;
    float left = vr.mirror & VR_MIRROR_LEFT ? (float)vr.targets[0].w / vr.targets[0].h : 0;
    float right = vr.mirror & VR_MIRROR_RIGHT ? (float)vr.targets[1].w / vr.targets[1].h : 0;
    struct vr_mirror_layout fit = vr_fit_mirror(w, h, left, right);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (i == 0 || vr.mirror == VR_MIRROR_RIGHT) glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer(0, 0, vr.targets[i].w, vr.targets[i].h,
                      i ? fit.split : fit.left, fit.bottom,
                      i ? fit.right : fit.split, fit.top, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, vr.fbo);
}

/* The world and the canopy for the present pose of the eye. */
static int draw_scene(int i, int width)
{
    const struct vr_eye *now = &vr.current[i];
    XrFovf f = vr.views[i].fov;
    GlEye eye = {.left = tanf(f.angleLeft), .right = tanf(f.angleRight),
                 .down = tanf(f.angleDown), .up = tanf(f.angleUp)};
    for (int k = 0; k < 9; ++k) eye.axes[k] = now->axes[k] / 16384.f;
    for (int k = 0; k < 3; ++k) eye.offset[k] = now->offset[k] / 256.f;
    return gl_flight_scene_eye(vr.flight, width, &eye) == 0;
}

/* Project the original eye's image plane into the newest asymmetric frustum.
 * Translation is already in the world image. The scene, the instruments and
 * dialogs use the present pose. */
static int draw_eye(int i, GLuint image, int width, int height, const struct vr_picture *picture,
                    int mirror)
{
    int dialog = picture->dialog != NULL;
    const struct vr_eye *now = &vr.current[i], *old = &vr.rendered[i];
    XrFovf f = vr.views[i].fov;
    glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        return SDL_SetError("Incomplete VR framebuffer (0x%x). Check GL and runtime GPU selection.", status);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glEnable(GL_TEXTURE_2D);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1, 1, 1, 1);
    glViewport(0, 0, width, height);
    int scene = vr.scene && vr.ready && !dialog;
    int smooth = scene && vr.smooth_edges &&
                 bind_smooth(width, height, image == vr.preview ? GL_RGBA8 : (GLenum)vr.format);
    if (scene && !smooth) {
        attach_depth(width, height);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            return SDL_SetError("Cannot attach a depth buffer for the headset");
    }
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | (scene ? GL_DEPTH_BUFFER_BIT : 0));
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(.01*tanf(f.angleLeft), .01*tanf(f.angleRight),
              .01*tanf(f.angleDown), .01*tanf(f.angleUp), .01, 100);
    glMatrixMode(GL_MODELVIEW);
    float camera[16] = {[15] = 1}, basis[16] = {[15] = 1};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            camera[col*4+row] = now->axes[3*row+col] / (row == 2 ? -16384.f : 16384.f);
            basis[col*4+row] = old->axes[3*col+row] / 16384.f;
        }
    }
    if (!dialog && vr.ready && !scene) {
        glLoadMatrixf(camera);
        glMultMatrixf(basis);
        float scale = 1.f / old->focal;
        glTranslatef((old->width/2 - old->center_x)*scale, 0, 0);
        quad(vr.world[i], old->width*scale, old->center_y*scale, old->height*scale, 1);
    }
    if (scene) {
        glDisable(GL_TEXTURE_2D);
        int ok = draw_scene(i, width);
        if (!smooth)
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
        if (!ok) return 0;
        glEnable(GL_TEXTURE_2D);
    }
    glLoadMatrixf(camera);
    glEnable(GL_BLEND);
    const float unit = -.3048f / 2560;
    if (!dialog && vr.ready && vr.panel_focal) {
        /* Collimate markings drawn over the forward view. */
        float scale = 1.f / vr.panel_focal;
        if (vr.has_art) quad(vr.overlay, vr.panel_width*scale, vr.panel_top*scale, vr.panel_height*scale, 1);
        if (scene) {
            float projection[16], matrix[16];
            glGetFloatv(GL_PROJECTION_MATRIX, projection);
            for (int k = 0; k < 16; ++k) {
                matrix[k] = 0;
                for (int m = 0; m < 4; ++m) matrix[k] += projection[4*m + k%4] * camera[k/4*4 + m];
            }
            float glass[3];
            for (int k = 0; k < 3; ++k) glass[k] = now->offset[k] * unit / .75f;
            gl_flight_hud_eye(vr.flight, matrix, glass, vr.box->palette);
            glEnable(GL_TEXTURE_2D);
        }
    }
    glTranslatef(now->offset[0]*unit, now->offset[1]*unit, now->offset[2]*unit);
    if (dialog) {
        /* A screen in the room, 2 m away. */
        float h = 1.8f * picture->screen, w = h * vr.dialog_aspect;
        if (w > 1.7f * h) h *= 1.7f * h / w, w = h * vr.dialog_aspect;
        quad(vr.dialog, w, h/2, h, 2);
    } else if (vr.ready && vr.panel_focal && !(scene && gl_flight_has_cockpit(vr.flight))) {
        float scale = .75f / vr.panel_focal;
        if (vr.has_art) quad(vr.panel, vr.panel_width*scale, vr.panel_top*scale, vr.panel_height*scale, .75f);
        if (scene && vr.has_tv) draw_tv(scale);
    }
    if (smooth) resolve(width, height);
    /* The window gets its own, flat menu. */
    if (mirror) mirror_eye(i);
    if (picture->menu[VR_MENU]) {
        /* Nearer than the instruments, with the panels around it turned in. */
        const float w = .72f, h = .54f, z = .7f, side = w * VR_SIDE_WIDTH / VR_MENU_WIDTH;
        quad(vr.menu[VR_MENU], w, h/2, h, z);
        for (int k = VR_MENU_LEFT; k <= VR_MENU_RIGHT; ++k) {
            float sign = k == VR_MENU_LEFT ? -1 : 1;
            if (!picture->menu[k]) continue;
            glPushMatrix();
            glTranslatef(sign * (w/2 + .02f), 0, z);
            glRotatef(sign * 35, 0, 1, 0);
            glTranslatef(sign * side/2, 0, 0);
            quad(vr.menu[k], side, h/2, h, 0);
            glPopMatrix();
        }
        if (picture->menu[VR_MENU_BOTTOM]) {
            glPushMatrix();
            glTranslatef(0, -h/2 - .01f, z);
            glRotatef(35, 1, 0, 0);
            quad(vr.menu[VR_MENU_BOTTOM], w, 0, h * VR_BOTTOM_HEIGHT / VR_MENU_HEIGHT, 0);
            glPopMatrix();
        }
    }
    glDisable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
    if (image != vr.preview)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) return SDL_SetError("OpenGL VR drawing failed (0x%x)", error);
    return 1;
}

static int poll_session(void)
{
    for (;;) {
        XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(vr.instance, &event);
        if (result == XR_EVENT_UNAVAILABLE) return 1;
        CHECK_XR(result);
        if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
            return SDL_SetError("The headset has ended");
        /* The player recentered in the runtime's own menu. */
        if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING)
            vr.seat = (struct vr_seat){0};
        if (event.type == XR_TYPE_EVENT_DATA_USER_PRESENCE_CHANGED_EXT)
            vr.present = ((XrEventDataUserPresenceChangedEXT *)&event)->isUserPresent;
#ifdef XR_EXT_view_configuration_views_change
        if (event.type == XR_TYPE_EVENT_DATA_VIEW_CONFIGURATION_VIEWS_CHANGED_EXT) {
            const XrEventDataViewConfigurationViewsChangedEXT *change = (const void *)&event;
            if (change->systemId == vr.system &&
                change->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
                vr.resize_pending = 1;
        }
#endif
        if (event.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        XrSessionState state = ((XrEventDataSessionStateChanged *)&event)->state;
        vr.visible = state == XR_SESSION_STATE_VISIBLE || state == XR_SESSION_STATE_FOCUSED;
        if (state == XR_SESSION_STATE_READY) {
            XrSessionBeginInfo begin = {.type = XR_TYPE_SESSION_BEGIN_INFO,
                .primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
            CHECK_XR(xrBeginSession(vr.session, &begin));
            vr.running = 1;
        } else if (state == XR_SESSION_STATE_STOPPING) {
            CHECK_XR(xrEndSession(vr.session));
            vr.running = 0;
        } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
            return SDL_SetError("The headset has ended");
        }
    }
}

static int render_views(XrTime time, XrCompositionLayerProjection *layer,
                        XrCompositionLayerProjectionView views[2], const struct vr_picture *picture)
{
    XrViewLocateInfo locate = {.type = XR_TYPE_VIEW_LOCATE_INFO, .space = vr.space,
        .displayTime = time, .viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
    XrViewState state = {.type = XR_TYPE_VIEW_STATE};
    uint32_t count;
    CHECK_XR(xrLocateViews(vr.session, &locate, &state, 2, &count, vr.views));
    const XrViewStateFlags valid = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (count != 2 || (state.viewStateFlags & valid) != valid) return 1;
    if (!update_views()) return 0;
    if (!picture->dialog && !picture->menu[VR_MENU] && !vr.ready) return 1;
    for (int i = 0; i < 2; ++i) {
        struct eye_target *target = &vr.targets[i];
        XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,
                                         .timeout = XR_INFINITE_DURATION};
        XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        uint32_t index;
        CHECK_XR(xrAcquireSwapchainImage(target->chain, &acquire, &index));
        CHECK_XR(xrWaitSwapchainImage(target->chain, &wait));
        int ok = draw_eye(i, target->images[index].image, target->w, target->h, picture, !picture->dialog);
        glFlush();
        CHECK_XR(xrReleaseSwapchainImage(target->chain, &release));
        if (!ok) return 0;
        views[i] = (XrCompositionLayerProjectionView){
            .type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
            .pose = vr.views[i].pose, .fov = vr.views[i].fov,
            .subImage = {.swapchain = target->chain, .imageRect.extent = {target->w, target->h}}
        };
    }
    layer->viewCount = 2;
    return 1;
}

/* The window's picture for the flat screen in the room. */
static int read_dialog(const struct vr_picture *picture)
{
    SDL_FRect bounds;
    if (!SDL_GetRenderLogicalPresentationRect(picture->dialog, &bounds)) return 0;
    SDL_Rect rect = {(int)bounds.x, (int)bounds.y, (int)bounds.w, (int)bounds.h};
    SDL_Surface *surface = SDL_RenderReadPixels(picture->dialog, &rect);
    if (!surface) return 0;
    SDL_Surface *rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(surface);
    if (!rgba) return 0;
    if (picture->pointer) {
        int size = SDL_max(12, rgba->h / 40);
        int x = (int)picture->pointer_x - rect.x;
        int y = (int)picture->pointer_y - rect.y;
        for (int row = 0; row < size; ++row) {
            SDL_Rect dark = {x, y + row, row * 2 / 3 + 2, 1}, light = {x + 1, y + row, row * 2 / 3, 1};
            SDL_FillSurfaceRect(rgba, &dark, 0xff000000u);
            if (row && row < size - 1) SDL_FillSurfaceRect(rgba, &light, 0xffffffffu);
        }
    }
    int ok = SDL_GL_MakeCurrent(vr.window, vr.context);
    if (ok) {
        vr.dialog_aspect = (float)rgba->w / rgba->h;
        glPixelStorei(GL_UNPACK_ROW_LENGTH, rgba->pitch / 4);
        upload(vr.dialog, rgba->w, rgba->h, rgba->pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    SDL_DestroySurface(rgba);
    return ok;
}

static void upload_picture(const struct vr_picture *picture)
{
    for (int k = 0; k < VR_MENU_COUNT; ++k) {
        if (!picture->menu[k] || picture->revision[k] == vr.revision[k]) continue;
        bool side = k == VR_MENU_LEFT || k == VR_MENU_RIGHT;
        upload(vr.menu[k], side ? VR_SIDE_WIDTH : VR_MENU_WIDTH,
               k == VR_MENU_BOTTOM ? VR_BOTTOM_HEIGHT : VR_MENU_HEIGHT, picture->menu[k]);
        vr.revision[k] = picture->revision[k];
    }
}

SDL_Surface *vr_preview(const struct vr_picture *picture)
{
    if (!vr.ready && !picture->dialog && !picture->menu[VR_MENU]) {
        SDL_SetError("No complete stereo frame yet");
        return NULL;
    }
    if (picture->dialog && !read_dialog(picture)) return NULL;
    if (!SDL_GL_MakeCurrent(vr.window, vr.context)) return NULL;
    upload_picture(picture);
    int w = vr.targets[0].w, h = vr.targets[0].h;
    if (!vr.pair || vr.pair->w != 2*w || vr.pair->h != h) {
        if (vr.pair) SDL_DestroySurface(vr.pair);
        vr.pair = SDL_CreateSurface(2*w, h, SDL_PIXELFORMAT_RGBA32);
        if (!vr.pair) return NULL;
        if (!vr.sim) upload(vr.preview, w, h, NULL);
    }
    for (int i = 0; i < 2; ++i) {
        if (!draw_eye(i, vr.preview, w, h, picture, 0)) return NULL;
        glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
        glPixelStorei(GL_PACK_ROW_LENGTH, vr.pair->pitch / 4);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                     (unsigned char *)vr.pair->pixels + i*w*4);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    SDL_FlipSurface(vr.pair, SDL_FLIP_VERTICAL);
    return vr.pair;
}

static void update_worn(void)
{
    int worn = vr_wear_poll();
    if (worn < 0) worn = vr.presence ? vr.present : vr.visible;
    vr.worn = worn;
}

int vr_frame(const struct vr_picture *picture)
{
    vr.shown = 0;
    if (!SDL_GL_MakeCurrent(vr.window, vr.context)) return 0;
    forget_errors();
    if (vr.sim) {
        if (picture->dialog || picture->menu[VR_MENU]) SDL_Delay(15);
        if (!update_views()) return 0;
        vr.shown = 1;
        if (picture->dialog || (!vr.ready && !picture->menu[VR_MENU]) || !vr.mirror) return 1;
        upload_picture(picture);
        int w = vr.targets[0].w, h = vr.targets[0].h;
        for (int i = 0; i < 2; ++i) {
            if ((vr.mirror & (1 << i)) && !draw_eye(i, vr.preview, w, h, picture, 1)) return 0;
        }
        if (picture->before_swap) picture->before_swap();
        return SDL_GL_SwapWindow(vr.window);
    }
    if (!poll_session()) return 0;
    update_worn();
    if (!vr.running) return 1;
    /* No acquired images and no frame in progress here. Older runtimes
     * may only expose the new recommendation on the next launch. */
    if (vr.resize_pending || (!vr.resize_events && SDL_GetTicks() >= vr.next_size_check)) {
        vr.resize_pending = 0;
        vr.next_size_check = SDL_GetTicks() + 2000;
        if (!refresh_targets())
            fprintf(stderr, "VR keeping previous resolution: %s\n", SDL_GetError());
    }
    int visible = vr.worn || !picture->only_worn;
    if (visible) {
        if (picture->dialog && !read_dialog(picture)) return 0;
        upload_picture(picture);
    }
    XrFrameState state = {.type = XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo wait = {.type = XR_TYPE_FRAME_WAIT_INFO};
    XrFrameBeginInfo begin = {.type = XR_TYPE_FRAME_BEGIN_INFO};
    CHECK_XR(xrWaitFrame(vr.session, &wait, &state));
    CHECK_XR(xrBeginFrame(vr.session, &begin));
    XrCompositionLayerProjectionView views[2];
    XrCompositionLayerProjection layer = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION,
                                          .space = vr.space, .views = views};
    int ok = !visible || !state.shouldRender ||
             render_views(state.predictedDisplayTime, &layer, views, picture);
    const XrCompositionLayerBaseHeader *layers[] = {(const XrCompositionLayerBaseHeader *)&layer};
    XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO, .displayTime = state.predictedDisplayTime,
                          .environmentBlendMode = vr.blend, .layerCount = layer.viewCount ? 1 : 0,
                          .layers = layers};
    CHECK_XR(xrEndFrame(vr.session, &end));
    if (SDL_GL_GetCurrentContext() != vr.context) SDL_GL_MakeCurrent(vr.window, vr.context);
    vr.shown = layer.viewCount != 0;
    if (ok && !picture->dialog && layer.viewCount && vr.mirror) {
        if (picture->before_swap) picture->before_swap();
        return SDL_GL_SwapWindow(vr.window);
    }
    return ok;
}

void vr_close(void)
{
    if (!vr.context) return;
    vr_wear_stop();
    SDL_GL_MakeCurrent(vr.window, vr.context);
    forget_errors();
    for (int i = 0; i < 2; ++i) destroy_target(&vr.targets[i]);
    if (vr.space) xrDestroySpace(vr.space);
    if (vr.session) xrDestroySession(vr.session);
    if (vr.instance) xrDestroyInstance(vr.instance);
    SDL_GL_MakeCurrent(vr.window, vr.context);
    glDeleteRenderbuffers(1, &vr.depth);
    glDeleteFramebuffers(1, &vr.fbo);
    glDeleteRenderbuffers(1, &vr.smooth_colour);
    glDeleteRenderbuffers(1, &vr.smooth_depth);
    glDeleteFramebuffers(1, &vr.smooth);
    glDeleteTextures(2, vr.world);
    glDeleteTextures(1, &vr.panel);
    glDeleteTextures(1, &vr.overlay);
    glDeleteTextures(1, &vr.dialog);
    glDeleteTextures(VR_MENU_COUNT, vr.menu);
    glDeleteTextures(1, &vr.preview);
    if (vr.pair) SDL_DestroySurface(vr.pair);
    /* Without a request the runner draws for the window only. */
    unsigned request = VR_REQUEST;
    __atomic_compare_exchange_n(&vr.box->state, &request, VR_IDLE, 0,
                                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    memset(&vr, 0, sizeof vr);
}
