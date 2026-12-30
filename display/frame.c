// The mapped Wayland rows are BGRX. Android's mutable RGBA_8888 bitmap
// stores R first. Convert while copying instead of staging in a Java int[].
#include <android/bitmap.h>
#include <jni.h>
#include <stdint.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

JNIEXPORT jboolean JNICALL
Java_com_pocketlinux_app_FrameCopy_blit(JNIEnv *env, jclass type, jobject bitmap,
                                       jobject source, jint stride, jint x, jint y, jint w, jint h) {
    (void)type;
    AndroidBitmapInfo info;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || stride <= 0 ||
        AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        (uint64_t)x + w > info.width || (uint64_t)y + h > info.height ||
        (uint64_t)x + w > (unsigned)stride || info.stride < (uint64_t)info.width * 4)
        return JNI_FALSE;

    const uint32_t *pixels = (*env)->GetDirectBufferAddress(env, source);
    jlong count = (*env)->GetDirectBufferCapacity(env, source);  // IntBuffer, in pixels
    if (!pixels || count < 0 || ((uint64_t)y + h - 1) * stride + x + w > (uint64_t)count)
        return JNI_FALSE;
    void *base;
    if (AndroidBitmap_lockPixels(env, bitmap, &base) != ANDROID_BITMAP_RESULT_SUCCESS)
        return JNI_FALSE;
    for (int row = 0; row < h; ++row) {
        const uint32_t *src = pixels + ((size_t)y + row) * stride + x;
        uint32_t *dst = (uint32_t *)((uint8_t *)base + ((size_t)y + row) * info.stride) + x;
        int i = 0;
#ifdef __aarch64__
        for (; i <= w - 16; i += 16) {
            uint8x16x4_t bgra = vld4q_u8((const uint8_t *)(src + i));
            uint8x16x4_t rgba = {{bgra.val[2], bgra.val[1], bgra.val[0], vdupq_n_u8(255)}};
            vst4q_u8((uint8_t *)(dst + i), rgba);
        }
#endif
        for (; i < w; ++i) {
            const uint32_t bgr = src[i];
            dst[i] = 0xff000000u | ((bgr & 0xffu) << 16) | (bgr & 0xff00u) | ((bgr >> 16) & 0xffu);
        }
    }
    AndroidBitmap_unlockPixels(env, bitmap);
    return JNI_TRUE;
}
