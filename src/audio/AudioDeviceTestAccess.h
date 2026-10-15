// Internal headless device seam: exercise real miniaudio lifecycle/recovery
// using its null backend, never the user's speakers or system audio settings.
#pragma once
namespace gvt {
class AudioEngine;
namespace detail {
struct AudioDeviceTestAccess {
    static bool useNullBackend(AudioEngine& engine);
    static void stopBackend(AudioEngine& engine);
    static void notifyInterruption(AudioEngine& engine);
    static bool backendActive(const AudioEngine& engine);
    // Availability seam only; output is still exercised through real offline
    // stereo/four-channel rendering, never the user's sound devices.
    static void setOfflineHeadphones(AudioEngine& engine, bool available);
    // Run the real primary producer and secondary consumer without devices.
    // Mirrors a stereo main output plus separately selected stereo headphones.
    static void renderSplitOutput(AudioEngine& engine, float* main, float* prep,
                                  int frames);
};
}
}
