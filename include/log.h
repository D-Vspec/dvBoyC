#pragma once

// Cross-platform logging abstraction.
// Desktop: maps to stdio (printf / fprintf).
// Android: maps to __android_log_print with appropriate log levels.

#ifdef __ANDROID__
#include <android/log.h>
#ifndef DVBOYC_LOG_TAG
#define DVBOYC_LOG_TAG "dvBoyC"
#endif

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  DVBOYC_LOG_TAG, __VA_ARGS__)
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, DVBOYC_LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  DVBOYC_LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, DVBOYC_LOG_TAG, __VA_ARGS__)

// Optional fatal (still returns); could add abort() if desired.
#define LOGF(...) __android_log_print(ANDROID_LOG_FATAL, DVBOYC_LOG_TAG, __VA_ARGS__)

#else  // __ANDROID__
#include <stdio.h>

// On desktop, send INFO/DEBUG to stdout, WARN/ERROR/FATAL to stderr.
#define LOGI(...) do { fprintf(stdout, __VA_ARGS__); } while(0)
#define LOGD(...) do { fprintf(stdout, __VA_ARGS__); } while(0)
#define LOGW(...) do { fprintf(stderr, __VA_ARGS__); } while(0)
#define LOGE(...) do { fprintf(stderr, __VA_ARGS__); } while(0)
#define LOGF(...) do { fprintf(stderr, __VA_ARGS__); } while(0)

#endif // __ANDROID__

// Convenience macro to log and append newline if caller forgets.
// Usage: LOG_LINE(LOGI, "Value=%d", v);
#define LOG_LINE(level_macro, fmt, ...) level_macro(fmt "\n" , ##__VA_ARGS__)
