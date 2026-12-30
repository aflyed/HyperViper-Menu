// Stand-in so the mod's sources can be syntax-checked without the Android NDK.
#pragma once
enum { ANDROID_LOG_INFO, ANDROID_LOG_ERROR };
extern "C" int __android_log_print(int, char const*, char const*, ...);
