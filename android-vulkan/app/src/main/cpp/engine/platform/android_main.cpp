#include "../app/ApexApp.h"
#include <android_native_app_glue.h>
#include <android/input.h>
#include <jni.h>
#include <chrono>

static apex::ApexApp* gApp = nullptr;
static apex::VkContext gVk;
static android_app* gNativeApp = nullptr;
static bool gReady = false;

namespace apex {
void PlatformIO::requestOpenModelPicker() const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "openModelPickerFromNative", "()V");
    if (mid) env->CallStaticVoidMethod(cls, mid);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
}

extern "C" JNIEXPORT void JNICALL
Java_com_apexpass_engine_ApexActivity_nativeOnModelPicked(JNIEnv* env, jclass, jstring jName, jbyteArray jBytes) {
    if (!gApp || !jName || !jBytes) return;
    const char* nameChars = env->GetStringUTFChars(jName, nullptr);
    jsize len = env->GetArrayLength(jBytes);
    std::vector<uint8_t> buf((size_t)len);
    env->GetByteArrayRegion(jBytes, 0, len, reinterpret_cast<jbyte*>(buf.data()));
    std::string nm = nameChars ? nameChars : "car.obj";
    if (nameChars) env->ReleaseStringUTFChars(jName, nameChars);
    gApp->onModelPicked(nm, std::move(buf));
}

static void handleCmd(android_app* app, int32_t cmd) {
    if (cmd == APP_CMD_INIT_WINDOW && app->window) {
        uint32_t w = (uint32_t)ANativeWindow_getWidth(app->window);
        uint32_t h = (uint32_t)ANativeWindow_getHeight(app->window);
        if (!gReady) {
            apex::PlatformIO io;
            io.assetManager = app->activity->assetManager;
            io.shaderDir = "shaders";
            io.filesDir = app->activity->internalDataPath ? app->activity->internalDataPath : "/data/local/tmp";
            if (gVk.initAndroid(app->window, w, h, false)) {
                gApp = new apex::ApexApp();
                gReady = gApp->init(io, gVk, true);
            }
        } else {
            gVk.recreateSwapchain(app->window, w, h);
            gApp->onResize(gVk, w, h);
        }
    } else if (cmd == APP_CMD_TERM_WINDOW) {
        if (gVk.device) vkDeviceWaitIdle(gVk.device);
    } else if (cmd == APP_CMD_WINDOW_RESIZED && gReady && app->window) {
        uint32_t w = (uint32_t)ANativeWindow_getWidth(app->window);
        uint32_t h = (uint32_t)ANativeWindow_getHeight(app->window);
        gVk.recreateSwapchain(app->window, w, h);
        gApp->onResize(gVk, w, h);
    } else if (cmd == APP_CMD_DESTROY) {
        if (gApp) { gApp->shutdown(gVk); delete gApp; gApp = nullptr; }
        gVk.shutdown();
        gReady = false;
    }
}

static int32_t handleInput(android_app*, AInputEvent* ev) {
    if (!gApp) return 0;
    int32_t type = AInputEvent_getType(ev);
    if (type == AINPUT_EVENT_TYPE_MOTION) {
        int32_t action = AMotionEvent_getAction(ev);
        int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
        int32_t idx = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
        if (masked == AMOTION_EVENT_ACTION_DOWN || masked == AMOTION_EVENT_ACTION_POINTER_DOWN) {
            gApp->onPointerDown(AMotionEvent_getPointerId(ev, idx), AMotionEvent_getX(ev, idx), AMotionEvent_getY(ev, idx));
        } else if (masked == AMOTION_EVENT_ACTION_UP || masked == AMOTION_EVENT_ACTION_POINTER_UP || masked == AMOTION_EVENT_ACTION_CANCEL) {
            gApp->onPointerUp(AMotionEvent_getPointerId(ev, idx), AMotionEvent_getX(ev, idx), AMotionEvent_getY(ev, idx));
        } else if (masked == AMOTION_EVENT_ACTION_MOVE) {
            size_t cnt = AMotionEvent_getPointerCount(ev);
            for (size_t i = 0; i < cnt; ++i) {
                gApp->onPointerMove(AMotionEvent_getPointerId(ev, i), AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i));
            }
        }
        return 1;
    } else if (type == AINPUT_EVENT_TYPE_KEY) {
        bool down = AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_DOWN;
        int32_t kc = AKeyEvent_getKeyCode(ev);
        if (kc == AKEYCODE_W || kc == AKEYCODE_DPAD_UP) gApp->onKey('W', down);
        else if (kc == AKEYCODE_S || kc == AKEYCODE_DPAD_DOWN) gApp->onKey('S', down);
        else if (kc == AKEYCODE_A || kc == AKEYCODE_DPAD_LEFT) gApp->onKey('A', down);
        else if (kc == AKEYCODE_D || kc == AKEYCODE_DPAD_RIGHT) gApp->onKey('D', down);
        else if (kc == AKEYCODE_SPACE) gApp->onKey(' ', down);
        else if (kc == AKEYCODE_SHIFT_LEFT || kc == AKEYCODE_SHIFT_RIGHT) gApp->onKey(16, down);
        return (kc == AKEYCODE_BACK) ? 0 : 1;
    }
    return 0;
}

extern "C" void android_main(android_app* app) {
    gNativeApp = app;
    app->onAppCmd = handleCmd;
    app->onInputEvent = handleInput;
    auto prev = std::chrono::steady_clock::now();

    while (!app->destroyRequested) {
        int events = 0;
        android_poll_source* src = nullptr;
        while (ALooper_pollOnce(gReady ? 0 : 10, nullptr, &events, (void**)&src) >= 0) {
            if (src) src->process(app, src);
            if (app->destroyRequested) break;
        }
        if (gReady && gApp && gVk.swapchain) {
            auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - prev).count();
            prev = now;
            uint32_t imgIdx = 0;
            if (gVk.beginFrame(imgIdx)) {
                gApp->tickAndRender(gVk, dt, imgIdx);
                if (!gVk.endFrame(imgIdx) && app->window) {
                    uint32_t w = (uint32_t)ANativeWindow_getWidth(app->window);
                    uint32_t h = (uint32_t)ANativeWindow_getHeight(app->window);
                    gVk.recreateSwapchain(app->window, w, h);
                    gApp->onResize(gVk, w, h);
                }
            }
        }
    }
    if (gApp) { gApp->shutdown(gVk); delete gApp; gApp = nullptr; }
    gVk.shutdown();
}
