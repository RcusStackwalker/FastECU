#include <jni.h>

#include "src/core_api/fastecu_core.h"

// Converts types between Kotlin and fastecu_core.h, and nothing else.

extern "C" JNIEXPORT jint JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_apiVersion(JNIEnv *, jclass)
{
    return static_cast<jint>(fe_api_version());
}
