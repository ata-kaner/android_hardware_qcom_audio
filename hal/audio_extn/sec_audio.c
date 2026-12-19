/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "audio_hw_sec"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <log/log.h>

#include "audio_hw.h"
#include "platform.h"
#include "platform_api.h"
#include "voice.h"
#include "voice_extn.h"
#include "sec_audio.h"

static struct audio_device *g_sec_adev_inst = NULL;

enum {
    SEC_FM_DEV_HEADSET = 0,
    SEC_FM_DEV_SPEAKER,
    SEC_FM_DEV_USB_HEADPHONES,
    SEC_FM_DEV_MAX
};

static int fm_pcm_device_table[SEC_FM_DEV_MAX][2] = {
    [SEC_FM_DEV_HEADSET]        = {-1, -1},
    [SEC_FM_DEV_SPEAKER]        = {-1, -1},
    [SEC_FM_DEV_USB_HEADPHONES] = {-1, -1},
};

struct audio_device *sec_get_audio_device_instance(void)
{
    return g_sec_adev_inst;
}

int sec_adev_open(struct audio_device *adev)
{
    struct sec_audio_device *sdev;

    if (!adev)
        return -EINVAL;

    sdev = (struct sec_audio_device *)calloc(1, sizeof(struct sec_audio_device));
    if (!sdev) {
        ALOGE("%s: failed to allocate sec_audio_device", __func__);
        return -ENOMEM;
    }

    sdev->dual_spk_left_power_enabled = true;
    sdev->upper_spk_amp_muted = false;
    sdev->spk_amp_muted = false;

    adev->sec_adev = sdev;
    g_sec_adev_inst = adev;

    return 0;
}

void sec_adev_close(struct audio_device *adev)
{
    if (!adev)
        return;

    if (adev->sec_adev) {
        if (adev->sec_adev->dsm_tx_pcm) {
            pcm_close(adev->sec_adev->dsm_tx_pcm);
            adev->sec_adev->dsm_tx_pcm = NULL;
        }
        free(adev->sec_adev);
        adev->sec_adev = NULL;
    }

    if (g_sec_adev_inst == adev)
        g_sec_adev_inst = NULL;
}

int sec_open_output_stream(struct stream_out *out)
{
    struct sec_stream_out *sout;

    if (!out)
        return -EINVAL;

    sout = (struct sec_stream_out *)calloc(1, sizeof(struct sec_stream_out));
    if (!sout) {
        ALOGE("%s: failed to allocate sec_stream_out", __func__);
        return -ENOMEM;
    }

    sout->initialized = true;
    out->sec_out = sout;
    return 0;
}

void sec_close_output_stream(struct stream_out *out)
{
    if (!out || !out->sec_out)
        return;

    free(out->sec_out);
    out->sec_out = NULL;
}

int sec_open_input_stream(struct stream_in *in)
{
    struct sec_stream_in *sin;

    if (!in)
        return -EINVAL;

    sin = (struct sec_stream_in *)calloc(1, sizeof(struct sec_stream_in));
    if (!sin) {
        ALOGE("%s: failed to allocate sec_stream_in", __func__);
        return -ENOMEM;
    }

    in->sec_in = sin;
    return 0;
}

void sec_close_input_stream(struct stream_in *in)
{
    if (!in || !in->sec_in)
        return;

    free(in->sec_in);
    in->sec_in = NULL;
}

static int sec_fm_snd_device_to_slot(snd_device_t snd_device)
{
    switch (snd_device) {
    case SND_DEVICE_OUT_FM_HEADSET:
        return SEC_FM_DEV_HEADSET;
    case SND_DEVICE_OUT_FM_SPEAKER:
        return SEC_FM_DEV_SPEAKER;
    case SND_DEVICE_OUT_FM_USB_HEADPHONES:
        return SEC_FM_DEV_USB_HEADPHONES;
    default:
        return -1;
    }
}

int sec_platform_set_snd_device_fm_pcm_id(snd_device_t snd_device, int type, int pcm_id)
{
    int slot;

    if (snd_device < SND_DEVICE_MIN || snd_device >= SND_DEVICE_MAX ||
        (type != PCM_PLAYBACK && type != PCM_CAPTURE)) {
        ALOGE("%s: Invalid snd_device = %d or type = %d", __func__, snd_device, type);
        return -EINVAL;
    }

    slot = sec_fm_snd_device_to_slot(snd_device);
    if (slot < 0)
        return 0;

    ALOGV("%s: fm_pcm_device_table[%d][%d] = %d", __func__, slot, type, pcm_id);
    fm_pcm_device_table[slot][type] = pcm_id;
    return 0;
}

int sec_platform_get_fm_pcm_device_id(struct audio_device *adev __unused,
                                      snd_device_t snd_device, int type)
{
    int slot;

    if (type != PCM_PLAYBACK && type != PCM_CAPTURE)
        return -EINVAL;

    slot = sec_fm_snd_device_to_slot(snd_device);
    if (slot >= 0 && fm_pcm_device_table[slot][type] >= 0)
        return fm_pcm_device_table[slot][type];

    return platform_get_pcm_device_id(USECASE_AUDIO_PLAYBACK_FM, type);
}

void sec_process_fm_pcm_id(const char **attr)
{
    int snd_device;
    int type;
    int id;

    if (!attr || !attr[0] || !attr[1] || strcmp(attr[0], "name") != 0) {
        ALOGE("%s: 'name' not found, no fm_pcm_id set!", __func__);
        return;
    }

    snd_device = platform_get_snd_device_index((char *)attr[1]);
    if (snd_device < 0) {
        ALOGE("%s: snd_device %s not found!", __func__, attr[1]);
        return;
    }

    if (!attr[2] || !attr[3] || strcmp(attr[2], "type") != 0) {
        ALOGE("%s: type not mentioned", __func__);
        return;
    }

    if (!strcasecmp(attr[3], "in")) {
        type = PCM_CAPTURE;
    } else if (!strcasecmp(attr[3], "out")) {
        type = PCM_PLAYBACK;
    } else {
        ALOGE("%s: type must be IN or OUT", __func__);
        return;
    }

    if (!attr[4] || !attr[5] || strcmp(attr[4], "id") != 0) {
        ALOGE("%s: id not mentioned", __func__);
        return;
    }

    id = atoi(attr[5]);
    sec_platform_set_snd_device_fm_pcm_id(snd_device, type, id);
}

void sec_add_path_name_by_device(struct audio_device *adev __unused,
                                 char *device_name, size_t max_len)
{
    char *spk_pos;
    char prefix[DEVICE_NAME_MAX_SIZE] = {0};
    char rebuilt[DEVICE_NAME_MAX_SIZE] = {0};
    size_t prefix_len;

    if (!device_name || max_len == 0)
        return;

    if (strstr(device_name, "loopback") != NULL)
        return;

    if (strstr(device_name, "dual-speaker") != NULL)
        return;

    spk_pos = strstr(device_name, "speaker");
    if (!spk_pos)
        return;

    prefix_len = (size_t)(spk_pos - device_name);
    if (prefix_len >= sizeof(prefix))
        return;

    memcpy(prefix, device_name, prefix_len);
    prefix[prefix_len] = '\0';

    snprintf(rebuilt, sizeof(rebuilt), "%sdual-%s", prefix, spk_pos);
    strlcpy(device_name, rebuilt, max_len);
}

void sec_set_speaker_amp_control(struct audio_device *adev)
{
    struct sec_audio_device *sdev;
    bool mute_upper = false;

    if (!adev || !adev->sec_adev || !adev->audio_route)
        return;

    sdev = adev->sec_adev;

    if ((!adev->primary_output ||
         !compare_device_type(&adev->primary_output->device_list, AUDIO_DEVICE_OUT_EARPIECE)) &&
        (adev->out_device & AUDIO_DEVICE_OUT_SPEAKER)) {
        mute_upper = !sdev->dual_spk_left_power_enabled;
    }

    if (sdev->upper_spk_amp_muted != mute_upper) {
        ALOGD("%s: %s upper-spk-amp-mute", __func__,
              mute_upper ? "enabling" : "disabling");
        if (mute_upper)
            audio_route_apply_and_update_path(adev->audio_route, "upper-spk-amp-mute");
        else
            audio_route_reset_and_update_path(adev->audio_route, "upper-spk-amp-mute");
        sdev->upper_spk_amp_muted = mute_upper;
    }
}

void sec_set_speaker_mute_control(struct audio_device *adev, const char *device_name,
                                  int uc_type, bool mute)
{
    struct sec_audio_device *sdev;
    bool active = false;

    if (!adev || !adev->sec_adev || !adev->audio_route || !device_name)
        return;

    sdev = adev->sec_adev;

    if (uc_type == VOIP_CALL) {
        active = voice_extn_compress_voip_is_started(adev);
    } else if (uc_type == VOICE_CALL) {
        active = voice_is_call_state_active(adev);
    } else {
        return;
    }

    if (!active)
        return;

    if (mute) {
        if (strstr(device_name, "speaker") != NULL && !sdev->spk_amp_muted) {
            audio_route_apply_and_update_path(adev->audio_route, "amp-mute");
            sdev->spk_amp_muted = true;
            ALOGD("%s: amp-mute enable", __func__);
        }
    } else {
        if (sdev->spk_amp_muted) {
            audio_route_reset_and_update_path(adev->audio_route, "amp-mute");
            sdev->spk_amp_muted = false;
            ALOGD("%s: amp-mute disable", __func__);
        }
    }
}

void sec_out_set_parameters(struct stream_out *out, struct str_parms *parms)
{
    struct audio_device *adev;
    char value[32] = {0};

    if (!out || !out->dev || !out->dev->sec_adev || !parms)
        return;

    adev = out->dev;

    if (str_parms_get_str(parms, "l_dual_speaker_amp_left_power_enable",
                          value, sizeof(value)) >= 0) {
        pthread_mutex_lock(&adev->lock);
        adev->sec_adev->dual_spk_left_power_enabled = (strcmp(value, "true") == 0);
        sec_set_speaker_amp_control(adev);
        pthread_mutex_unlock(&adev->lock);
    }
}
