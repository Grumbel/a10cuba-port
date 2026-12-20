/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* OpenXR runs in the native SDL host. The game can take several refresh
 * intervals to produce a new pair, so reproject the last pair on every
 * headset frame and draw the instruments with the latest pose. */
#include "vr.h"
#include "vr_math.h"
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
    XrInstance instance;
    XrSession session;
    XrSpace space;
    XrEnvironmentBlendMode blend;
    struct eye_target targets[2];
    XrView views[2];
    struct vr_seat seat;
    struct vr_mailbox *box;
    struct vr_eye rendered[2], current[2];
    int running, center, sim, ready, panel_top, panel_focal;
    GLuint fbo, world[2], panel, overlay, menu, preview;
    SDL_Surface *pair;
} vr;

static int xr_ok(XrResult result, const char *call)
{
    if (XR_SUCCEEDED(result)) return 1;
    char reason[XR_MAX_RESULT_STRING_SIZE] = "";
    if (vr.instance) xrResultToString(vr.instance, result, reason);
    return SDL_SetError("OpenXR %s failed (%d %s). Check the runtime and XR_RUNTIME_JSON.",
                        call, result, reason);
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
        .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT,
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

static int start_runtime(void)
{
    /* SteamVR loads libraries by soname. Resolve them from the host's Nix RUNPATH. */
    const char *libs[] = {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"};
    for (unsigned i = 0; i < sizeof libs / sizeof libs[0]; ++i)
        dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);

    XrGraphicsBindingOpenGLXlibKHR glx = {.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR};
    XrGraphicsBindingEGLMNDX egl = {.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX};
    if (!graphics_binding(&glx, &egl)) return 0;
    const char *extensions[] = {XR_KHR_OPENGL_ENABLE_EXTENSION_NAME, XR_MNDX_EGL_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ci = {
        .type = XR_TYPE_INSTANCE_CREATE_INFO,
        .applicationInfo = {.applicationName = "A-10 Cuba!", .apiVersion = XR_API_VERSION_1_0},
        .enabledExtensionCount = glx.glxContext ? 1 : 2, .enabledExtensionNames = extensions
    };
    XrResult result = xrCreateInstance(&ci, &vr.instance);
    if (result == XR_ERROR_EXTENSION_NOT_PRESENT && !glx.glxContext)
        return SDL_SetError("Runtime lacks OpenGL or XR_MNDX_egl_enable. Try SDL_VIDEO_DRIVER=x11.");
    if (!xr_ok(result, "xrCreateInstance")) return 0;
    XrSystemGetInfo info = {.type = XR_TYPE_SYSTEM_GET_INFO,
                            .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId system;
    CHECK_XR(xrGetSystem(vr.instance, &info, &system));
    PFN_xrGetOpenGLGraphicsRequirementsKHR requirements;
    CHECK_XR(xrGetInstanceProcAddr(vr.instance, "xrGetOpenGLGraphicsRequirementsKHR",
                                   (PFN_xrVoidFunction *)&requirements));
    XrGraphicsRequirementsOpenGLKHR req = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
    CHECK_XR(requirements(vr.instance, system, &req));
    GLint major, minor;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (XR_MAKE_VERSION(major, minor, 0) < req.minApiVersionSupported)
        return SDL_SetError("OpenXR needs OpenGL %u.%u, context has %d.%d",
                            XR_VERSION_MAJOR(req.minApiVersionSupported),
                            XR_VERSION_MINOR(req.minApiVersionSupported), major, minor);
    XrViewConfigurationView config[2] = {
        {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}, {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}
    };
    uint32_t n;
    XrViewConfigurationType stereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    CHECK_XR(xrEnumerateViewConfigurationViews(vr.instance, system, stereo, 2, &n, config));
    if (n != 2) return SDL_SetError("OpenXR headset needs two views");
    XrEnvironmentBlendMode modes[3];
    CHECK_XR(xrEnumerateEnvironmentBlendModes(vr.instance, system, stereo, 3, &n, modes));
    if (!n) return SDL_SetError("Missing OpenXR environment blend mode");
    vr.blend = modes[0];
    XrSessionCreateInfo session = {.type = XR_TYPE_SESSION_CREATE_INFO, .systemId = system,
                                   .next = glx.glxContext ? (const void *)&glx : (const void *)&egl};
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
    for (int i = 0; i < 2; ++i)
        if (!create_target(&vr.targets[i], config[i], format)) return 0;
    fprintf(stderr, "OpenXR via %s, %dx%d and %dx%d\n", glx.glxContext ? "GLX" : "EGL",
            vr.targets[0].w, vr.targets[0].h, vr.targets[1].w, vr.targets[1].h);
    return 1;
}

static int simulate(const char *angles)
{
    float yaw, pitch, roll;
    char extra;
    if (sscanf(angles, "%f,%f,%f%c", &yaw, &pitch, &roll, &extra) != 3 ||
        !isfinite(yaw) || !isfinite(pitch) || !isfinite(roll))
        return SDL_SetError("--vr-sim expects yaw,pitch,roll in degrees");
    const float half_degree = 0.00872664626f;
    float sy = sinf(-yaw*half_degree), cy = cosf(-yaw*half_degree);
    float sp = sinf(pitch*half_degree), cp = cosf(pitch*half_degree);
    float sr = sinf(-roll*half_degree), cr = cosf(-roll*half_degree);
    XrQuaternionf q = {cy*sp*cr + sy*cp*sr, sy*cp*cr - cy*sp*sr,
                       cy*cp*sr - sy*sp*cr, cy*cp*cr + sy*sp*sr};
    for (int i = 0; i < 2; ++i) {
        float x = i ? .032f : -.032f;
        vr.views[i].pose.orientation = q;
        vr.views[i].pose.position = (XrVector3f){
            x*(1-2*(q.y*q.y+q.z*q.z)), 2*x*(q.x*q.y+q.w*q.z), 2*x*(q.x*q.z-q.w*q.y)
        };
        vr.views[i].fov = (XrFovf){-.78539816f, .78539816f, .78539816f, -.78539816f};
    }
    vr.sim = 1;
    return 1;
}

int vr_open(struct vr_mailbox *mailbox, const char *simulation)
{
    vr.box = mailbox;
    for (int i = 0; i < 2; ++i) vr.views[i].type = XR_TYPE_VIEW;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    vr.window = SDL_CreateWindow("A-10 OpenXR", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!vr.window || !(vr.context = SDL_GL_CreateContext(vr.window))) return 0;
    SDL_GL_ResetAttributes();
    if (simulation) {
        if (!simulate(simulation)) return 0;
    } else {
        if (!start_runtime()) return 0;
        vr.center = 1;
    }
    glGenFramebuffers(1, &vr.fbo);
    glGenTextures(2, vr.world);
    glGenTextures(1, &vr.panel);
    glGenTextures(1, &vr.overlay);
    glGenTextures(1, &vr.menu);
    glGenTextures(1, &vr.preview);
    glBindTexture(GL_TEXTURE_2D, vr.preview);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, VR_SIZE, VR_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glEnable(GL_TEXTURE_2D);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0, 0, 0, 1);
    return 1;
}

void vr_recenter(void)
{
    vr.center = 1;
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

static void indexed(GLuint texture, int w, int h, const unsigned char *pixels,
                    const unsigned char *mask)
{
    static uint32_t rgba[VR_SIZE * VR_SIZE];
    uint32_t palette[256];
    memcpy(palette, vr.box->palette, sizeof palette);
    for (int i = 0; i < w*h; ++i) {
        uint32_t color = palette[pixels[i]] | 0xff000000u;
        if (!mask) rgba[i] = color;
        else if (texture == vr.overlay) rgba[i] = mask[i] == VR_OVERLAY ? color : 0;
        else if (mask[i] == VR_GLASS) rgba[i] = 0x20000000u; /* approximate 1/8 tint */
        else rgba[i] = mask[i] == VR_PANEL ? color : 0;
    }
    upload(texture, w, h, rgba);
}

static void update_views(void)
{
    struct vr_mailbox *box = vr.box;
    if (vr.center) {
        vr_center(&vr.seat, vr.views);
        vr.center = 0;
    }
    for (int i = 0; i < 2; ++i)
        vr_camera(&vr.seat, &vr.views[i], &vr.current[i]);

    unsigned state = __atomic_load_n(&box->state, __ATOMIC_ACQUIRE);
    if (state == VR_READY) {
        memcpy(vr.rendered, box->eyes, sizeof vr.rendered);
        for (int i = 0; i < 2; ++i)
            indexed(vr.world[i], VR_SIZE, VR_SIZE, box->world[i], NULL);
        vr.panel_top = box->panel_top;
        vr.panel_focal = box->panel_focal;
        if (vr.panel_focal) {
            indexed(vr.panel, VR_WIDTH, VR_HEIGHT, box->panel, box->mask);
            indexed(vr.overlay, VR_WIDTH, VR_HEIGHT, box->panel, box->mask);
        }
        vr.ready = 1;
    } else if (state == VR_BUSY || (state == VR_REQUEST && !vr_claim(box))) {
        return;
    }
    memcpy(box->eyes, vr.current, sizeof box->eyes);
    __atomic_store_n(&box->state, VR_REQUEST, __ATOMIC_RELEASE);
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

/* Project the original eye's image plane into the newest asymmetric frustum.
 * Translation is already in the world image. Only the finite cockpit plane
 * and dialogs need the current translation during late composition. */
static int draw_eye(int i, GLuint image, int width, int height, int dialog)
{
    const struct vr_eye *now = &vr.current[i], *old = &vr.rendered[i];
    XrFovf f = vr.views[i].fov;
    glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        return SDL_SetError("Incomplete VR framebuffer (0x%x). Check GL and runtime GPU selection.", status);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glViewport(0, 0, width, height);
    glClear(GL_COLOR_BUFFER_BIT);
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
    if (!dialog && vr.ready) {
        glLoadMatrixf(camera);
        glMultMatrixf(basis);
        float size = (float)VR_SIZE / old->focal;
        quad(vr.world[i], size, size/2, size, 1);
    }
    glLoadMatrixf(camera);
    glEnable(GL_BLEND);
    if (!dialog && vr.ready && vr.panel_focal) {
        /* Collimate markings drawn over the forward view. */
        float scale = 1.f / vr.panel_focal;
        quad(vr.overlay, VR_WIDTH*scale, vr.panel_top*scale, VR_HEIGHT*scale, 1);
    }
    float unit = -.3048f / 2560;
    glTranslatef(now->offset[0]*unit, now->offset[1]*unit, now->offset[2]*unit);
    if (dialog) {
        quad(vr.menu, 1.28f, .48f, .96f, 1.2f);
    } else if (vr.ready && vr.panel_focal) {
        float scale = .75f / vr.panel_focal;
        quad(vr.panel, VR_WIDTH*scale, vr.panel_top*scale, VR_HEIGHT*scale, .75f);
    }
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) return SDL_SetError("OpenGL VR drawing failed (0x%x)", error);
    return 1;
}

SDL_Surface *vr_preview(void)
{
    if (!vr.ready) {
        SDL_SetError("No complete stereo frame yet");
        return NULL;
    }
    if (!SDL_GL_MakeCurrent(vr.window, vr.context)) return NULL;
    if (!vr.pair) vr.pair = SDL_CreateSurface(2*VR_SIZE, VR_SIZE, SDL_PIXELFORMAT_RGBA32);
    if (!vr.pair) return NULL;
    for (int i = 0; i < 2; ++i) {
        if (!draw_eye(i, vr.preview, VR_SIZE, VR_SIZE, 0)) return NULL;
        glBindFramebuffer(GL_FRAMEBUFFER, vr.fbo);
        glPixelStorei(GL_PACK_ROW_LENGTH, vr.pair->pitch / 4);
        glReadPixels(0, 0, VR_SIZE, VR_SIZE, GL_RGBA, GL_UNSIGNED_BYTE,
                     (unsigned char *)vr.pair->pixels + i*VR_SIZE*4);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    SDL_FlipSurface(vr.pair, SDL_FLIP_VERTICAL);
    return vr.pair;
}

static int poll_session(void)
{
    for (;;) {
        XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(vr.instance, &event);
        if (result == XR_EVENT_UNAVAILABLE) return 1;
        CHECK_XR(result);
        if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
            return SDL_SetError("OpenXR instance lost");
        if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING)
            vr.center = 1;
        if (event.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        XrSessionState state = ((XrEventDataSessionStateChanged *)&event)->state;
        if (state == XR_SESSION_STATE_READY) {
            XrSessionBeginInfo begin = {.type = XR_TYPE_SESSION_BEGIN_INFO,
                .primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
            CHECK_XR(xrBeginSession(vr.session, &begin));
            vr.running = 1;
            vr.center = 1;
        } else if (state == XR_SESSION_STATE_STOPPING) {
            CHECK_XR(xrEndSession(vr.session));
            vr.running = 0;
        } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
            return SDL_SetError("OpenXR session ended");
        }
    }
}

static int render_views(XrTime time, XrCompositionLayerProjection *layer,
                        XrCompositionLayerProjectionView views[2], int dialog)
{
    XrViewLocateInfo locate = {.type = XR_TYPE_VIEW_LOCATE_INFO, .space = vr.space,
        .displayTime = time, .viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
    XrViewState state = {.type = XR_TYPE_VIEW_STATE};
    uint32_t count;
    CHECK_XR(xrLocateViews(vr.session, &locate, &state, 2, &count, vr.views));
    const XrViewStateFlags valid = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (count != 2 || (state.viewStateFlags & valid) != valid) return 1;
    update_views();
    if (!dialog && !vr.ready) return 1;
    for (int i = 0; i < 2; ++i) {
        struct eye_target *target = &vr.targets[i];
        XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,
                                         .timeout = XR_INFINITE_DURATION};
        XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        uint32_t index;
        CHECK_XR(xrAcquireSwapchainImage(target->chain, &acquire, &index));
        CHECK_XR(xrWaitSwapchainImage(target->chain, &wait));
        int ok = draw_eye(i, target->images[index].image, target->w, target->h, dialog);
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

int vr_frame(SDL_Renderer *dialog)
{
    if (!vr.box) return 1;
    if (!SDL_GL_MakeCurrent(vr.window, vr.context)) return 0;
    if (vr.sim) {
        if (dialog) SDL_Delay(15);
        update_views();
        return 1;
    }
    if (!poll_session()) return 0;
    if (!vr.running) {
        if (dialog) SDL_Delay(15);
        return 1;
    }
    if (dialog) {
        SDL_FRect bounds;
        if (!SDL_GetRenderLogicalPresentationRect(dialog, &bounds)) return 0;
        SDL_Rect rect = {(int)bounds.x, (int)bounds.y, (int)bounds.w, (int)bounds.h};
        SDL_Surface *surface = SDL_RenderReadPixels(dialog, &rect);
        if (!surface) return 0;
        SDL_Surface *rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(surface);
        if (!rgba) return 0;
        if (!SDL_GL_MakeCurrent(vr.window, vr.context)) {
            SDL_DestroySurface(rgba);
            return 0;
        }
        upload(vr.menu, rgba->w, rgba->h, rgba->pixels);
        SDL_DestroySurface(rgba);
    }
    XrFrameState state = {.type = XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo wait = {.type = XR_TYPE_FRAME_WAIT_INFO};
    XrFrameBeginInfo begin = {.type = XR_TYPE_FRAME_BEGIN_INFO};
    CHECK_XR(xrWaitFrame(vr.session, &wait, &state));
    CHECK_XR(xrBeginFrame(vr.session, &begin));
    XrCompositionLayerProjectionView views[2];
    XrCompositionLayerProjection layer = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION,
                                          .space = vr.space, .views = views};
    int ok = !state.shouldRender || render_views(state.predictedDisplayTime, &layer, views, dialog != NULL);
    const XrCompositionLayerBaseHeader *layers[] = {(const XrCompositionLayerBaseHeader *)&layer};
    XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO, .displayTime = state.predictedDisplayTime,
                          .environmentBlendMode = vr.blend, .layerCount = layer.viewCount ? 1 : 0,
                          .layers = layers};
    CHECK_XR(xrEndFrame(vr.session, &end));
    return ok;
}

void vr_close(void)
{
    if (vr.context) SDL_GL_MakeCurrent(vr.window, vr.context);
    for (int i = 0; i < 2; ++i) {
        if (vr.targets[i].chain) xrDestroySwapchain(vr.targets[i].chain);
        free(vr.targets[i].images);
    }
    if (vr.space) xrDestroySpace(vr.space);
    if (vr.session) xrDestroySession(vr.session);
    if (vr.instance) xrDestroyInstance(vr.instance);
    if (vr.pair) SDL_DestroySurface(vr.pair);
    if (vr.context) SDL_GL_DestroyContext(vr.context);
    if (vr.window) SDL_DestroyWindow(vr.window);
}
