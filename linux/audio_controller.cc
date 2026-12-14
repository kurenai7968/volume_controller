#include "include/volume_controller/audio_controller.h"
#include <iostream>
#include <chrono>
#include <thread>
#include <vector>
#include <poll.h>

namespace
{
    const char *kPlaybackElements[] = {
        "Master",
        "PCM",
        "Speaker",
        "Headphone",
        "SoftMaster",
    };
}

AudioController::AudioController()
    : cardName_("default")
{
    open_mixer();
}

AudioController::AudioController(const std::string cardName)
    : cardName_(cardName)
{
    open_mixer();
}

AudioController::~AudioController()
{
    stop_listening_for_volume_changes();

    if (master_element_)
    {
        master_element_ = nullptr;
    }
    if (mixerHandle_)
    {
        snd_mixer_close(mixerHandle_);
        mixerHandle_ = nullptr;
    }
}

bool AudioController::fail(const std::string &error)
{
    last_error_ = error;
    return false;
}

void AudioController::open_mixer()
{
    if (snd_mixer_open(&mixerHandle_, 0))
    {
        mixerHandle_ = nullptr;
        fail("Failed to open mixer");
        return;
    }

    if (snd_mixer_attach(mixerHandle_, cardName_.c_str()))
    {
        snd_mixer_close(mixerHandle_);
        mixerHandle_ = nullptr;
        fail("Failed to attach mixer to card: " + cardName_);
        return;
    }

    if (snd_mixer_selem_register(mixerHandle_, nullptr, nullptr))
    {
        snd_mixer_close(mixerHandle_);
        mixerHandle_ = nullptr;
        fail("Failed to register mixer elements");
        return;
    }

    if (snd_mixer_load(mixerHandle_))
    {
        snd_mixer_close(mixerHandle_);
        mixerHandle_ = nullptr;
        fail("Failed to load mixer controls");
        return;
    }

    master_element_ = find_playback_element();
    if (!master_element_)
    {
        snd_mixer_close(mixerHandle_);
        mixerHandle_ = nullptr;
        fail("No playback mixer element found");
    }
}

snd_mixer_elem_t *AudioController::find_playback_element()
{
    for (const char *name : kPlaybackElements)
    {
        snd_mixer_elem_t *elem = get_mixer_element(name);
        if (elem && snd_mixer_selem_has_playback_volume(elem))
        {
            return elem;
        }
    }
    return nullptr;
}

snd_mixer_elem_t *AudioController::get_mixer_element(const std::string &channel) const
{
    if (!mixerHandle_)
    {
        return nullptr;
    }
    snd_mixer_selem_id_t *sid;
    snd_mixer_selem_id_alloca(&sid);
    snd_mixer_selem_id_set_name(sid, channel.c_str());

    return snd_mixer_find_selem(mixerHandle_, sid);
}

bool AudioController::get_volume(double *volume)
{
    if (!volume)
    {
        return fail("No destination for the volume");
    }
    if (!master_element_)
    {
        return fail("Mixer or master element not initialized for get_volume");
    }

    snd_mixer_handle_events(mixerHandle_);

    long min, max;
    snd_mixer_selem_get_playback_volume_range(master_element_, &min, &max);
    if (max - min == 0)
    {
        *volume = 0.0;
        return true;
    }

    long raw_volume;
    if (snd_mixer_selem_get_playback_volume(master_element_, SND_MIXER_SCHN_FRONT_LEFT, &raw_volume))
    {
        return fail("Failed to get volume for playback channel");
    }

    *volume = (double)(raw_volume - min) / (max - min);
    return true;
}

bool AudioController::set_volume(double volume_percent)
{
    if (!master_element_)
    {
        return fail("Mixer or master element not initialized for set_volume");
    }

    double volume_decimal = volume_percent;
    if (volume_decimal < 0.0)
        volume_decimal = 0.0;
    if (volume_decimal > 1.0)
        volume_decimal = 1.0;

    if (volume_decimal != 0.0)
    {
        temp_mute_volume_ = -1.0;
    }

    long min, max;
    snd_mixer_selem_get_playback_volume_range(master_element_, &min, &max);

    long rawVolume = min + (long)((max - min) * volume_decimal);

    if (snd_mixer_selem_set_playback_volume_all(master_element_, rawVolume))
    {
        return fail("Failed to set volume for playback channel");
    }
    return true;
}

bool AudioController::is_muted(bool *muted)
{
    if (!muted)
    {
        return fail("No destination for the mute state");
    }
    if (!master_element_)
    {
        return fail("Mixer or master element not initialized for is_muted");
    }

    if (!snd_mixer_selem_has_playback_switch(master_element_))
    {
        double volume = 0.0;
        if (!get_volume(&volume))
        {
            return false;
        }
        *muted = volume == 0.0;
        return true;
    }

    int mute_state;
    if (snd_mixer_selem_get_playback_switch(master_element_, SND_MIXER_SCHN_FRONT_LEFT, &mute_state))
    {
        return fail("Failed to get mute state for playback channel");
    }

    *muted = mute_state == 0;
    return true;
}

bool AudioController::set_mute(bool mute)
{
    if (!master_element_)
    {
        return fail("Mixer or master element not initialized for set_mute");
    }

    if (!snd_mixer_selem_has_playback_switch(master_element_))
    {
        if (mute)
        {
            double volume = 0.0;
            if (!get_volume(&volume))
            {
                return false;
            }
            temp_mute_volume_ = volume;
            return set_volume(0.0);
        }
        if (temp_mute_volume_ >= 0.0)
        {
            const double restore = temp_mute_volume_;
            temp_mute_volume_ = -1.0;
            return set_volume(restore);
        }
        return true;
    }

    if (snd_mixer_selem_set_playback_switch_all(master_element_, mute ? 0 : 1))
    {
        return fail("Failed to set mute state for playback channel");
    }
    return true;
}

void AudioController::check_volume_and_notify()
{
    if (!master_element_ || !volume_change_callback_)
    {
        return;
    }

    double volume = 0.0;
    if (!get_volume(&volume))
    {
        return;
    }

    if (last_known_volume_ != volume)
    {
        last_known_volume_ = volume;
        volume_change_callback_(volume, callback_user_data_);
    }
}

gpointer AudioController::volume_listener_thread_func_static(gpointer data)
{
    AudioController *self = static_cast<AudioController *>(data);
    self->volume_listener_loop();
    return nullptr;
}

void AudioController::volume_listener_loop()
{
    if (!mixerHandle_)
    {
        return;
    }

    double initial_volume = 0.0;
    if (get_volume(&initial_volume))
    {
        last_known_volume_ = initial_volume;
        if (fetch_initial_volume && volume_change_callback_)
        {
            volume_change_callback_(last_known_volume_, callback_user_data_);
        }
    }

    int descriptor_count = snd_mixer_poll_descriptors_count(mixerHandle_);
    std::vector<struct pollfd> poll_fds;
    if (descriptor_count > 0)
    {
        poll_fds.resize(static_cast<size_t>(descriptor_count));
    }

    while (listening_for_volume_changes_.load())
    {
        if (descriptor_count > 0)
        {
            if (snd_mixer_poll_descriptors(mixerHandle_, poll_fds.data(), descriptor_count) < 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            int ready = poll(poll_fds.data(), static_cast<nfds_t>(descriptor_count), 200);
            if (ready > 0)
            {
                unsigned short revents = 0;
                snd_mixer_poll_descriptors_revents(
                    mixerHandle_, poll_fds.data(), descriptor_count, &revents);
                if (revents & (POLLIN | POLLERR | POLLNVAL))
                {
                    snd_mixer_handle_events(mixerHandle_);
                    check_volume_and_notify();
                }
            }
        }
        else
        {
            check_volume_and_notify();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

bool AudioController::start_listening_for_volume_changes(VolumeChangeCallback callback, gpointer user_data)
{
    if (listening_for_volume_changes_.load())
    {
        return true;
    }

    if (!mixerHandle_)
    {
        return fail("No mixer to listen to for volume changes");
    }

    volume_change_callback_ = callback;
    callback_user_data_ = user_data;
    listening_for_volume_changes_.store(true);

    GError *error = nullptr;
    volume_listener_thread_ = g_thread_try_new("volume-listener", volume_listener_thread_func_static, this, &error);
    if (!volume_listener_thread_)
    {
        std::cerr << "Failed to create volume listener thread: " << (error ? error->message : "Unknown error") << std::endl;
        if (error)
            g_error_free(error);
        listening_for_volume_changes_.store(false);
        return fail("Failed to start the volume listener thread");
    }

    return true;
}

void AudioController::stop_listening_for_volume_changes()
{
    if (!listening_for_volume_changes_.load())
    {
        return;
    }

    listening_for_volume_changes_.store(false);

    if (volume_listener_thread_)
    {
        g_thread_join(volume_listener_thread_);
        volume_listener_thread_ = nullptr;
    }
}
