#include "../app/ApexApp.h"
#include "../vk/CustomDriverLoader.h"
#include <android_native_app_glue.h>
#include <android/input.h>
#include <jni.h>
#include <chrono>

static apex::ApexApp* gApp = nullptr;
static apex::VkContext gVk;
static apex::CustomDriverLoader gCustomDriver;
static android_app* gNativeApp = nullptr;
static bool gReady = false;
static bool gHasWindow = false;
static bool gInitFailed = false;
static bool gResetDt = true;
static bool gDriverSentinelCleared = false;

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
void PlatformIO::requestOpenDriverPicker() const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "openDriverPickerFromNative", "()V");
    if (mid) env->CallStaticVoidMethod(cls, mid);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::saveScreenshotToGallery(const std::string& fileName, const std::vector<uint8_t>& pngBytes) const {
    if (!gNativeApp || !gNativeApp->activity || pngBytes.empty()) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "saveScreenshotToGalleryFromNative", "(Ljava/lang/String;[B)V");
    if (mid) {
        jstring jn = env->NewStringUTF(fileName.c_str());
        jbyteArray jb = env->NewByteArray((jsize)pngBytes.size());
        if (jb) {
            env->SetByteArrayRegion(jb, 0, (jsize)pngBytes.size(), reinterpret_cast<const jbyte*>(pngBytes.data()));
            env->CallStaticVoidMethod(cls, mid, jn, jb);
            env->DeleteLocalRef(jb);
        }
        env->DeleteLocalRef(jn);
    }
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::setVrrTarget(bool enabled, float targetHz) const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "setVrrTargetFromNative", "(ZF)V");
    if (mid) env->CallStaticVoidMethod(cls, mid, enabled ? JNI_TRUE : JNI_FALSE, (jfloat)targetHz);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::setMulticastLock(bool hold) const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "setMulticastLockFromNative", "(Z)V");
    if (mid) env->CallStaticVoidMethod(cls, mid, hold ? JNI_TRUE : JNI_FALSE);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::startWifiDirect() const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "startWifiDirectFromNative", "()V");
    if (mid) env->CallStaticVoidMethod(cls, mid);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::requestNetworkPermission(bool netBlocked) const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "requestNetworkPermFromNative", "(Z)V");
    if (mid) env->CallStaticVoidMethod(cls, mid, netBlocked ? JNI_TRUE : JNI_FALSE);
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
void PlatformIO::copyText(const std::string& text) const {
    if (!gNativeApp || !gNativeApp->activity) return;
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "copyTextFromNative", "(Ljava/lang/String;)V");
    if (mid) {
        jstring js = env->NewStringUTF(text.c_str());
        env->CallStaticVoidMethod(cls, mid, js);
        env->DeleteLocalRef(js);
    }
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
}
std::string PlatformIO::readClipboard() const {
    if (!gNativeApp || !gNativeApp->activity) return "";
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return "";
    std::string out;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "readClipboardFromNative", "()Ljava/lang/String;");
    if (mid) {
        jstring js = (jstring)env->CallStaticObjectMethod(cls, mid);
        if (js) {
            const char* cs = env->GetStringUTFChars(js, nullptr);
            if (cs) { out = cs; env->ReleaseStringUTFChars(js, cs); }
            env->DeleteLocalRef(js);
        }
    }
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
    return out;
}
std::string PlatformIO::getLocalIpv4() const {
    if (!gNativeApp || !gNativeApp->activity) return "";
    JavaVM* vm = gNativeApp->activity->vm;
    JNIEnv* env = nullptr;
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return "";
    std::string out;
    jclass cls = env->GetObjectClass(gNativeApp->activity->clazz);
    jmethodID mid = env->GetStaticMethodID(cls, "getLocalIpv4FromNative", "()Ljava/lang/String;");
    if (mid) {
        jstring js = (jstring)env->CallStaticObjectMethod(cls, mid);
        if (js) {
            const char* cs = env->GetStringUTFChars(js, nullptr);
            if (cs) { out = cs; env->ReleaseStringUTFChars(js, cs); }
            env->DeleteLocalRef(js);
        }
    }
    env->DeleteLocalRef(cls);
    vm->DetachCurrentThread();
    return out;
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

extern "C" JNIEXPORT void JNICALL
Java_com_apexpass_engine_ApexActivity_nativeOnDriverImported(JNIEnv* env, jclass, jstring jId) {
    if (!gApp || !jId) return;
    const char* cs = env->GetStringUTFChars(jId, nullptr);
    std::string id = cs ? cs : "";
    if (cs) env->ReleaseStringUTFChars(jId, cs);
    gApp->onDriverImported(id);
}

extern "C" JNIEXPORT void JNICALL
Java_com_apexpass_engine_ApexActivity_nativeOnP2pConnected(JNIEnv* env, jclass, jstring jIp, jboolean isGroupOwner) {
    if (!gApp || !jIp) return;
    const char* cs = env->GetStringUTFChars(jIp, nullptr);
    std::string ip = cs ? cs : "192.168.49.1";
    if (cs) env->ReleaseStringUTFChars(jIp, cs);
    gApp->onP2pConnected(ip, isGroupOwner == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_apexpass_engine_ApexActivity_nativeOnP2pStatus(JNIEnv* env, jclass, jstring jMsg) {
    if (!gApp || !jMsg) return;
    const char* cs = env->GetStringUTFChars(jMsg, nullptr);
    std::string msg = cs ? cs : "";
    if (cs) env->ReleaseStringUTFChars(jMsg, cs);
    gApp->onP2pStatus(msg);
}

static bool initEngineForWindow(android_app* app) {
    if (!app || !app->window) return false;
    int32_t iw = ANativeWindow_getWidth(app->window);
    int32_t ih = ANativeWindow_getHeight(app->window);
    if (iw <= 0 || ih <= 0) {
        APEX_LOGW("Deferring Vulkan init until window has non-zero size (%dx%d)", iw, ih);
        return false;
    }
    uint32_t w = (uint32_t)iw;
    uint32_t h = (uint32_t)ih;
    std::string filesDir = app->activity->internalDataPath ? app->activity->internalDataPath : "/data/local/tmp";
    if (gCustomDriver.tryOpenActive(filesDir)) {
        gVk.customGipa = gCustomDriver.gipa();
        gVk.customDriverActive = true;
        gVk.customDriverStatus = gCustomDriver.status();
    } else {
        gVk.customGipa = nullptr;
        gVk.customDriverActive = false;
        gVk.customDriverStatus = gCustomDriver.status();
    }
    APEX_LOGI("Initializing ApexEngine for ANativeWindow %ux%u (driver: %s)", w, h, gVk.customDriverStatus.c_str());
    if (!gVk.initAndroid(app->window, w, h, false)) {
        APEX_LOGE("gVk.initAndroid FAILED for %ux%u", w, h);
        gVk.shutdown();
        apex::CustomDriverLoader::clearBootSentinel(filesDir);
        gInitFailed = true;
        return false;
    }
    apex::PlatformIO io;
    io.assetManager = app->activity->assetManager;
    io.shaderDir = "shaders";
    io.filesDir = filesDir;
    gApp = new apex::ApexApp();
    if (!gApp->init(io, gVk, true)) {
        APEX_LOGE("ApexApp::init FAILED — check earlier ApexEngine log lines for missing assets or pipeline errors");
        gApp->shutdown(gVk);
        delete gApp;
        gApp = nullptr;
        gVk.shutdown();
        apex::CustomDriverLoader::clearBootSentinel(filesDir);
        gInitFailed = true;
        return false;
    }
    gReady = true;
    gInitFailed = false;
    gResetDt = true;
    gDriverSentinelCleared = false;
    APEX_LOGI("ApexEngine READY (%ux%u, swapFmt=%d, hdr=%d, gpu=%s)",
              gVk.swapExtent.width, gVk.swapExtent.height, (int)gVk.swapFormat, gVk.hdrSupported ? 1 : 0, gVk.gpuName.c_str());
    return true;
}

static void handleCmd(android_app* app, int32_t cmd) {
    if (cmd == APP_CMD_INIT_WINDOW && app->window) {
        gHasWindow = true;
        int32_t iw = ANativeWindow_getWidth(app->window);
        int32_t ih = ANativeWindow_getHeight(app->window);
        APEX_LOGI("APP_CMD_INIT_WINDOW (%dx%d, ready=%d)", iw, ih, gReady ? 1 : 0);
        if (!gReady && !gInitFailed) {
            initEngineForWindow(app);
        } else if (gReady && iw > 0 && ih > 0) {
            uint32_t w = (uint32_t)iw, h = (uint32_t)ih;
            if (gVk.recreateSurfaceAndSwapchain(app->window, w, h)) {
                gApp->onResize(gVk, gVk.swapExtent.width, gVk.swapExtent.height);
                gResetDt = true;
            } else {
                APEX_LOGE("recreateSurfaceAndSwapchain failed on APP_CMD_INIT_WINDOW");
            }
        }
    } else if (cmd == APP_CMD_TERM_WINDOW) {
        APEX_LOGI("APP_CMD_TERM_WINDOW");
        gHasWindow = false;
        if (gVk.device) {
            gVk.destroySurfaceAndSwapchain();
        }
    } else if (cmd == APP_CMD_WINDOW_RESIZED && app->window) {
        int32_t iw = ANativeWindow_getWidth(app->window);
        int32_t ih = ANativeWindow_getHeight(app->window);
        if (!gReady && !gInitFailed && iw > 0 && ih > 0) {
            initEngineForWindow(app);
        } else if (gReady && gHasWindow && gVk.surface && iw > 0 && ih > 0) {
            if (gVk.recreateSwapchain(app->window, (uint32_t)iw, (uint32_t)ih)) {
                gApp->onResize(gVk, gVk.swapExtent.width, gVk.swapExtent.height);
            }
        }
    } else if (cmd == APP_CMD_CONFIG_CHANGED && gReady && gHasWindow && gVk.surface && app->window) {
        int32_t iw = ANativeWindow_getWidth(app->window);
        int32_t ih = ANativeWindow_getHeight(app->window);
        if (iw > 0 && ih > 0 && gVk.recreateSwapchain(app->window, (uint32_t)iw, (uint32_t)ih)) {
            gApp->onResize(gVk, gVk.swapExtent.width, gVk.swapExtent.height);
        }
    } else if (cmd == APP_CMD_GAINED_FOCUS) {
        gResetDt = true;
    } else if (cmd == APP_CMD_DESTROY) {
        APEX_LOGI("APP_CMD_DESTROY");
        gHasWindow = false;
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
    gReady = false;
    gHasWindow = false;
    gInitFailed = false;
    gResetDt = true;
    app->onAppCmd = handleCmd;
    app->onInputEvent = handleInput;
    auto prev = std::chrono::steady_clock::now();

    APEX_LOGI("android_main started");
    while (!app->destroyRequested) {
        int events = 0;
        android_poll_source* src = nullptr;
        int timeoutMs = (gReady && gHasWindow && gVk.swapchain) ? 0 : 30;
        while (ALooper_pollOnce(timeoutMs, nullptr, &events, (void**)&src) >= 0) {
            timeoutMs = 0;
            if (src) src->process(app, src);
            if (app->destroyRequested) break;
        }
        if (app->destroyRequested) break;
        if (gReady && gHasWindow && gApp && gVk.swapchain) {
            auto now = std::chrono::steady_clock::now();
            float dt = gResetDt ? 0.0f : std::chrono::duration<float>(now - prev).count();
            prev = now;
            bool wasReset = gResetDt;
            gResetDt = false;
            uint32_t imgIdx = 0;
            const auto _tW0 = std::chrono::steady_clock::now();
            const bool _began = gVk.beginFrame(imgIdx);
            const float _wMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - _tW0).count();
            if (_began) {
                uint64_t desiredNs = 0;
                if (gApp->wantsGeneratedPresent()) {
                    desiredNs = gApp->renderHeldFrame(gVk, wasReset ? 0.0f : dt, imgIdx);
                } else {
                    desiredNs = gApp->tickAndRender(gVk, wasReset ? 0.016f : dt, imgIdx);
                }
                const auto _tP0 = std::chrono::steady_clock::now();
                const bool _presOk = gVk.endFrame(imgIdx, desiredNs);
                const float _pMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - _tP0).count();
                gApp->setFrameSyncMs(_wMs, _pMs);
                if (!_presOk && gHasWindow && app->window) {
                    int32_t iw = ANativeWindow_getWidth(app->window);
                    int32_t ih = ANativeWindow_getHeight(app->window);
                    if (iw > 0 && ih > 0 && gVk.recreateSwapchain(app->window, (uint32_t)iw, (uint32_t)ih)) {
                        gApp->onResize(gVk, gVk.swapExtent.width, gVk.swapExtent.height);
                    }
                } else {
                    gApp->flushPendingPhoto(gVk, true);
                    if (!gDriverSentinelCleared) {
                        gDriverSentinelCleared = true;
                        std::string fd = app->activity->internalDataPath ? app->activity->internalDataPath : "/data/local/tmp";
                        apex::CustomDriverLoader::clearBootSentinel(fd);
                    }
                }
            } else if (gHasWindow && app->window) {
                int32_t iw = ANativeWindow_getWidth(app->window);
                int32_t ih = ANativeWindow_getHeight(app->window);
                if (iw > 0 && ih > 0 && gVk.recreateSwapchain(app->window, (uint32_t)iw, (uint32_t)ih)) {
                    gApp->onResize(gVk, gVk.swapExtent.width, gVk.swapExtent.height);
                }
            }
        }
    }
    if (gApp) { gApp->shutdown(gVk); delete gApp; gApp = nullptr; }
    gVk.shutdown();
    gCustomDriver.close();
    gReady = false;
    gHasWindow = false;
}
