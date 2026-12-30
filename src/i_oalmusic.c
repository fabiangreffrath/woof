//
// Copyright(C) 2023 Roman Fomin
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// DESCRIPTION:
//

#include "al.h"
#include "alc.h"
#include "alext.h"
#include "ebur128.h"

#include "doomtype.h"
#include "i_oalcommon.h"
#include "i_oalstream.h"
#include "i_printf.h"
#include "i_sound.h"
#include "i_timer.h"
#include "i_thread.h"
#include "m_array.h"
#include "m_config.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Define the number of buffers and buffer size (in milliseconds) to use. 4
// buffers with 4096 samples each gives a nice per-chunk size, and lets the
// queue last for about half second at 44.1khz.
#define NUM_BUFFERS    4
#define BUFFER_SAMPLES 4096

// Auto gain tuning.
#define AUTO_GAIN_TARGET_LUFS     -18.0f
#define AUTO_GAIN_CEILING         0.891251f // -1 dBFS sample peak
#define AUTO_GAIN_MIN_GAIN        0.01f
#define AUTO_GAIN_MAX_GAIN        10.0f
#define AUTO_GAIN_MIN_GAIN_FLOOR  0.0001f
#define AUTO_GAIN_DEADBAND_LU     0.5f
#define AUTO_GAIN_SLEW_DB_PER_SEC 5.0f

static stream_module_t *all_modules[] =
{
#if defined (HAVE_FLUIDSYNTH)
    &stream_fl_module,
#endif
    &stream_opl_module,
    &stream_clap_module,
#if defined (HAVE_SNDFILE)
    &stream_snd_module,
#endif
#if defined(HAVE_LIBXMP)
    &stream_xmp_module,
#endif
    &stream_mp3_module
};

static stream_module_t *stream_modules[] =
{
#if defined (HAVE_SNDFILE)
    &stream_snd_module,
#endif
#if defined(HAVE_LIBXMP)
    &stream_xmp_module,
#endif
    &stream_mp3_module
};

static stream_module_t *midi_modules[] =
{
#if defined (HAVE_FLUIDSYNTH)
    &stream_fl_module,
#endif
    &stream_opl_module,
    &stream_clap_module
};

static stream_module_t *active_module;

typedef struct
{
    // These are the buffers and source to play out through OpenAL with
    ALuint buffers[NUM_BUFFERS];
    ALuint source;

    byte *data;
    boolean looping;
    boolean paused;

    ALfloat gain;
    ALfloat auto_gain;

    // The format of the output stream
    ALenum format;
    ALsizei freq;
    ALsizei frame_size;
    int channels;

    uint64_t total_frames;
    uint64_t last_analysis_frame;
    double peak_max;
    boolean auto_gain_playing;
} stream_player_t;

static stream_player_t player;

static thread_t *player_thread_handle;
static atomicint_t player_thread_running;

static boolean music_initialized;

static ebur128_state *ebur_state;
boolean auto_gain;

static void ApplySourceGain(void)
{
    alSourcef(player.source, AL_GAIN, player.gain * player.auto_gain);
}

static void ShutdownAutoGain(void)
{
    if (ebur_state)
    {
        ebur128_destroy(&ebur_state);
    }
}

static void InitAutoGain(void)
{
    if (player.format == AL_FORMAT_MONO16
        || player.format == AL_FORMAT_MONO_FLOAT32)
    {
        player.channels = 1;
    }
    else
    {
        player.channels = 2;
    }

    ShutdownAutoGain();

    player.auto_gain = 1.0f;
    player.total_frames = 0;
    player.last_analysis_frame = 0;
    player.peak_max = 0.0;
    player.auto_gain_playing = false;

    ebur_state = ebur128_init(player.channels, player.freq,
        EBUR128_MODE_I | EBUR128_MODE_SAMPLE_PEAK | EBUR128_MODE_HISTOGRAM);

    if (ebur_state == NULL)
    {
        I_Printf(VB_WARNING, "InitAutoGain: Failed to initialize EBU R128 state");
        return;
    }

    if (player.channels == 1
        && ebur128_set_channel(ebur_state, 0, EBUR128_DUAL_MONO)
               != EBUR128_SUCCESS)
    {
        I_Printf(VB_WARNING, "InitAutoGain: Failed to set dual-mono channel");
    }
}

static void AutoGain(uint32_t frames)
{
    if (!auto_gain || !ebur_state)
    {
        return;
    }

    int result;

    if (player.format == AL_FORMAT_MONO16 || player.format == AL_FORMAT_STEREO16)
    {
        result = ebur128_add_frames_short(ebur_state, (int16_t *)player.data, frames);
    }
    else
    {
        result = ebur128_add_frames_float(ebur_state, (float *)player.data, frames);
    }

    if (result != EBUR128_SUCCESS)
    {
        I_Printf(VB_ERROR, "AutoGain: Failed to analyze audio frames");
        ShutdownAutoGain();
        player.auto_gain = 1.0f;
        ApplySourceGain();
        return;
    }

    player.total_frames += frames;

    // Track the maximum sample peak over the whole stream.
    double peak_max = player.peak_max;
    for (int c = 0; c < player.channels; ++c)
    {
        double peak = 0.0;
        if (ebur128_prev_sample_peak(ebur_state, c, &peak) == EBUR128_SUCCESS
            && peak > peak_max)
        {
            peak_max = peak;
        }
    }
    player.peak_max = peak_max;

    boolean gain_changed = false;

    // Clamp immediately so a stale gain can never exceed the peak ceiling.
    if (player.peak_max > 0.0)
    {
        const float peak_limit =
            (float)(AUTO_GAIN_CEILING / player.peak_max);
        if (player.auto_gain > peak_limit)
        {
            player.auto_gain = MAX(peak_limit, AUTO_GAIN_MIN_GAIN_FLOOR);
            gain_changed = true;
        }
    }

    const uint64_t analysis_frames = (player.freq + 5) / 10;

    if (player.total_frames - player.last_analysis_frame < analysis_frames)
    {
        if (gain_changed)
        {
            ApplySourceGain();
        }
        return;
    }

    const uint64_t elapsed_frames = player.total_frames - player.last_analysis_frame;
    player.last_analysis_frame = player.total_frames;

    // For a partially filled 400 ms window, ebur128 still divides the
    // accumulated energy by the full window length; undo that bias.
    const uint64_t window_frames = analysis_frames * 4;

    double loudness = 0.0;
    boolean have_loudness = false;

    if (player.total_frames < window_frames)
    {
        double momentary = 0.0;
        if (ebur128_loudness_momentary(ebur_state, &momentary) == EBUR128_SUCCESS
            && momentary > -70.0)
        {
            loudness =
                momentary
                + 10.0 * log10((double)window_frames / player.total_frames);
            have_loudness = true;
        }
    }
    else
    {
        double global = 0.0;
        if (ebur128_loudness_global(ebur_state, &global) == EBUR128_SUCCESS
            && global > -70.0)
        {
            loudness = global;
            have_loudness = true;
        }
    }

    if (have_loudness)
    {
        float target_gain =
            DB_TO_GAIN(AUTO_GAIN_TARGET_LUFS - (float)loudness);
        target_gain = CLAMP(target_gain, AUTO_GAIN_MIN_GAIN, AUTO_GAIN_MAX_GAIN);

        if (player.peak_max > 0.0)
        {
            target_gain = MIN(
                target_gain, (float)(AUTO_GAIN_CEILING / player.peak_max));
            target_gain = MAX(target_gain, AUTO_GAIN_MIN_GAIN_FLOOR);
        }

        if (!player.auto_gain_playing)
        {
            // Pre-buffered audio is inaudible yet, so snap to the estimate.
            if (player.auto_gain != target_gain)
            {
                player.auto_gain = target_gain;
                gain_changed = true;
            }
        }
        else
        {
            const float current_db = 20.0f * log10f(player.auto_gain);
            const float target_db = 20.0f * log10f(target_gain);
            const float diff_db = target_db - current_db;

            if (fabsf(diff_db) > AUTO_GAIN_DEADBAND_LU)
            {
                const float max_step =
                    AUTO_GAIN_SLEW_DB_PER_SEC * (float)elapsed_frames
                    / (float)player.freq;
                const float step = CLAMP(diff_db, -max_step, max_step);
                player.auto_gain *= DB_TO_GAIN(step);
                gain_changed = true;
            }
        }
    }

    if (gain_changed)
    {
        ApplySourceGain();
    }
}

static boolean UpdatePlayer(void)
{
    ALint processed, state;

    // Get relevant source info
    alGetSourcei(player.source, AL_SOURCE_STATE, &state);
    alGetSourcei(player.source, AL_BUFFERS_PROCESSED, &processed);
    if (alGetError() != AL_NO_ERROR)
    {
        I_Printf(VB_ERROR, "UpdatePlayer: Error checking source state");
        return false;
    }

    // Unqueue and handle each processed buffer
    while (processed > 0)
    {
        uint32_t frames;
        ALuint bufid;
        ALsizei size;

        alSourceUnqueueBuffers(player.source, 1, &bufid);
        processed--;

        // Read the next chunk of data, refill the buffer, and queue it back on
        // the source.
        frames = active_module->I_FillStream(player.data, BUFFER_SAMPLES);

        if (frames > 0)
        {
            AutoGain(frames);
        }

        if (frames > 0)
        {
            size = frames * player.frame_size;
            alBufferData(bufid, player.format, player.data, size, player.freq);
            alSourceQueueBuffers(player.source, 1, &bufid);
        }
        if (alGetError() != AL_NO_ERROR)
        {
            I_Printf(VB_ERROR, "UpdatePlayer: Error buffering data");
            return false;
        }
    }

    // Make sure the source hasn't underrun
    if (state != AL_PLAYING && state != AL_PAUSED)
    {
        ALint queued;

        // If no buffers are queued, playback is finished
        alGetSourcei(player.source, AL_BUFFERS_QUEUED, &queued);
        if (queued == 0)
        {
            return false;
        }

        if (!player.paused)
        {
            alSourcePlay(player.source);
            if (alGetError() != AL_NO_ERROR)
            {
                I_Printf(VB_ERROR, "UpdatePlayer: Error restarting playback");
                return false;
            }
        }
    }

    return true;
}

static boolean StartPlayer(void)
{
    int i;

    player.data = malloc(BUFFER_SAMPLES * player.frame_size);
    player.auto_gain_playing = false;

    // Rewind the source position and clear the buffer queue.
    alSourceRewind(player.source);
    alSourcei(player.source, AL_BUFFER, 0);

    active_module->I_PlayStream(player.looping);

    // Fill the buffer queue
    for (i = 0; i < NUM_BUFFERS; i++)
    {
        uint32_t frames;
        ALsizei size;

        // Get some data to give it to the buffer
        frames = active_module->I_FillStream(player.data, BUFFER_SAMPLES);

        if (frames < 1)
        {
            break;
        }

        if (frames > 0)
        {
            AutoGain(frames);
        }

        size = frames * player.frame_size;

        alBufferData(player.buffers[i], player.format, player.data, size,
                     player.freq);
    }
    if (alGetError() != AL_NO_ERROR)
    {
        I_Printf(VB_ERROR, "StartPlayer: Error buffering for playback.");
        return false;
    }

    alSourceQueueBuffers(player.source, i, player.buffers);
    ApplySourceGain();
    player.auto_gain_playing = true;

    return true;
}

static int PlayerThread(void *unused)
{
    I_SetCurrentThreadPriority();

    StartPlayer();

    while (I_AtomicLoad(&player_thread_running))
    {
        if (!UpdatePlayer())
        {
            I_AtomicExchange(&player_thread_running, 0);
        }

        I_Sleep(1);
    }

    return 0;
}

boolean I_OAL_InitStream(void)
{
    if (alcGetCurrentContext() == NULL || music_initialized)
    {
        return false;
    }

    alGenBuffers(NUM_BUFFERS, player.buffers);
    alGenSources(1, &player.source);

    alSourcef(player.source, AL_MAX_GAIN, 10.0f);

    // Set parameters so mono sources play out the front-center speaker and
    // won't distance attenuate.
    alSource3i(player.source, AL_POSITION, 0, 0, -1);
    alSourcei(player.source, AL_SOURCE_RELATIVE, AL_TRUE);
    alSourcei(player.source, AL_ROLLOFF_FACTOR, 0);

    // Bypass speaker virtualization for music.
    if (alIsExtensionPresent("AL_SOFT_direct_channels"))
    {
        alSourcei(player.source, AL_DIRECT_CHANNELS_SOFT, AL_TRUE);
    }

    // Bypass speaker virtualization for music.
    if (alIsExtensionPresent("AL_SOFT_source_spatialize"))
    {
        alSourcei(player.source, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
    }

    for (int i = 0; i < arrlen(stream_modules); ++i)
    {
        stream_modules[i]->I_InitStream(0);
    }

    music_initialized = true;

    return true;
}

void I_OAL_ShutdownStream(void)
{
    if (!music_initialized)
    {
        return;
    }

    for (int i = 0; i < arrlen(stream_modules); ++i)
    {
        stream_modules[i]->I_ShutdownStream();
    }

    ShutdownAutoGain();

    alDeleteSources(1, &player.source);
    alDeleteBuffers(NUM_BUFFERS, player.buffers);
    if (alGetError() != AL_NO_ERROR)
    {
        I_Printf(VB_ERROR, "I_OAL_ShutdownStream: Failed to delete object IDs.");
    }

    memset(&player, 0, sizeof(stream_player_t));

    music_initialized = false;
}

static boolean I_OAL_InitMusic(const char *module_name, int device)
{
    for (int i = 0; i < arrlen(midi_modules); ++i)
    {
        const char **strings = midi_modules[i]->I_DeviceList();

        if (!strcasecmp(module_name, midi_modules[i]->module_name)
            && device >= 0 && device < array_size(strings))
        {
            return midi_modules[i]->I_InitStream(device);
        }
    }

    return false;
}

#if defined(HAVE_FLUIDSYNTH)
static int fl_gain;
#endif

static int opl_gain;
static int clap_gain;

static void I_OAL_SetMusicVolume(int volume)
{
    if (!music_initialized)
    {
        return;
    }

    player.gain = (ALfloat)volume / 15.0f;

    if (!auto_gain)
    {
        if (active_module == &stream_opl_module)
        {
            player.gain *= (ALfloat)DB_TO_GAIN(opl_gain);
        }
    #if defined(HAVE_FLUIDSYNTH)
        else if (active_module == &stream_fl_module)
        {
            player.gain *= (ALfloat)DB_TO_GAIN(fl_gain);
        }
    #endif
        else if (active_module == &stream_clap_module)
        {
            player.gain *= (ALfloat)DB_TO_GAIN(clap_gain);
        }
    }

    ApplySourceGain();
}

static void I_OAL_PauseSong(void *handle)
{
    if (!music_initialized)
    {
        return;
    }

    alSourcePause(player.source);
    player.paused = true;
}

static void I_OAL_ResumeSong(void *handle)
{
    if (!music_initialized)
    {
        return;
    }

    alSourcePlay(player.source);
    player.paused = false;
}

static void I_OAL_PlaySong(void *handle, boolean looping)
{
    if (!music_initialized)
    {
        return;
    }

    player.looping = looping;

    if (!player.paused)
    {
        alSourcePlay(player.source);
        if (alGetError() != AL_NO_ERROR)
        {
            I_Printf(VB_ERROR, "I_OAL_PlaySong: Error starting playback.");
            return;
        }
    }

    I_AtomicExchange(&player_thread_running, 1);
    player_thread_handle = I_ThreadCreate(PlayerThread, "OAL Music", NULL);
}

static void I_OAL_StopSong(void *handle)
{
    if (!music_initialized || !I_AtomicLoad(&player_thread_running))
    {
        return;
    }

    alSourceStop(player.source);

    I_AtomicExchange(&player_thread_running, 0);
    I_ThreadJoin(player_thread_handle);

    // Drop the prebuffered audio of the stopped song, it must not be heard
    // again when the next song starts playing.
    alSourcei(player.source, AL_BUFFER, 0);

    if (alGetError() != AL_NO_ERROR)
    {
        I_Printf(VB_ERROR, "I_OAL_StopSong: Error stopping playback.");
    }
}

static void I_OAL_UnRegisterSong(void *handle)
{
    if (!music_initialized)
    {
        return;
    }

    if (active_module)
    {
        active_module->I_CloseStream();
    }

    ShutdownAutoGain();

    if (player.data)
    {
        free(player.data);
        player.data = NULL;
    }
}

static void I_OAL_ShutdownMusic(void)
{
    if (!music_initialized)
    {
        return;
    }

    I_OAL_StopSong(NULL);
    I_OAL_UnRegisterSong(NULL);

    for (int i = 0; i < arrlen(midi_modules); ++i)
    {
        midi_modules[i]->I_ShutdownStream();
    }
}

// Prebuffers some audio from the file, and starts playing the source.

static void *I_OAL_RegisterSong(void *data, int len)
{
    if (!music_initialized)
    {
        return NULL;
    }

    for (int i = 0; i < arrlen(all_modules); ++i)
    {
        if (all_modules[i]->I_OpenStream(data, len, &player.format,
                                            &player.freq, &player.frame_size))
        {
            active_module = all_modules[i];
            InitAutoGain();
            return (void *)1;
        }
    }

    return NULL;
}

static mn_midi_module_t *I_OAL_ModuleList(void)
{
    static mn_midi_module_t *modules = NULL;

    if (array_size(modules))
    {
        return modules;
    }

    for (int i = 0; i < arrlen(midi_modules); ++i)
    {
        mn_midi_module_t module = {
            .module_name = midi_modules[i]->module_name,
            .devices = midi_modules[i]->I_DeviceList()
        };
        array_push(modules, module);
    }

    return modules;
}

static void I_OAL_BindVariables(void)
{
    BIND_BOOL(auto_gain, true, "Auto Gain");
#if defined (HAVE_FLUIDSYNTH)
    BIND_NUM(fl_gain, 0, -20, 20, "[FluidSynth] Gain [dB]");
#endif
    BIND_NUM(opl_gain, 0, -20, 20, "[OPL3 Emulation] Gain [dB]");
    BIND_NUM(clap_gain, 0, -20, 20, "[CLAP Plugin] Gain [dB]");
    for (int i = 0; i < arrlen(midi_modules); ++i)
    {
        midi_modules[i]->I_BindVariables();
    }
}

static const char *I_OAL_MusicFormat(void)
{
    if (active_module)
    {
        return active_module->I_MusicFormat();
    }
    return "None";
}

music_module_t music_oal_module =
{
    .module_name      = "OpenAL Music Stream",
    .I_InitMusic      = I_OAL_InitMusic,
    .I_ShutdownMusic  = I_OAL_ShutdownMusic,
    .I_SetMusicVolume = I_OAL_SetMusicVolume,
    .I_PauseSong      = I_OAL_PauseSong,
    .I_ResumeSong     = I_OAL_ResumeSong,
    .I_RegisterSong   = I_OAL_RegisterSong,
    .I_PlaySong       = I_OAL_PlaySong,
    .I_StopSong       = I_OAL_StopSong,
    .I_UnRegisterSong = I_OAL_UnRegisterSong,
    .I_ModuleList     = I_OAL_ModuleList,
    .I_BindVariables  = I_OAL_BindVariables,
    .I_MusicFormat    = I_OAL_MusicFormat,
};
