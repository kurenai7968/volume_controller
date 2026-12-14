#include "include/volume_controller/audio_controller.h"

#include <flutter_linux/flutter_linux.h>

namespace
{
    FlMethodResponse *unavailable(AudioController *controller)
    {
        return FL_METHOD_RESPONSE(fl_method_error_response_new(
            "AudioUnavailable", controller->last_error().c_str(), nullptr));
    }
}

FlMethodResponse *get_volume(AudioController *controller)
{
    double volume = 0.0;
    if (!controller->get_volume(&volume))
    {
        return unavailable(controller);
    }
    g_autoptr(FlValue) result = fl_value_new_float(volume);
    return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

FlMethodResponse *set_volume(AudioController *controller, double volume)
{
    if (volume < 0.0 || volume > 1.0)
    {
        return FL_METHOD_RESPONSE(fl_method_error_response_new(
            "InvalidArgument", "Volume must be between 0 and 1", nullptr));
    }
    if (!controller->set_volume(volume))
    {
        return unavailable(controller);
    }
    return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}

FlMethodResponse *is_muted(AudioController *controller)
{
    bool muted = false;
    if (!controller->is_muted(&muted))
    {
        return unavailable(controller);
    }
    g_autoptr(FlValue) result = fl_value_new_bool(muted);
    return FL_METHOD_RESPONSE(fl_method_success_response_new(result));
}

FlMethodResponse *set_mute(AudioController *controller, bool mute)
{
    if (!controller->set_mute(mute))
    {
        return unavailable(controller);
    }
    return FL_METHOD_RESPONSE(fl_method_success_response_new(nullptr));
}
