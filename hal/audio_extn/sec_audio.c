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

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <cutils/properties.h>
#include <log/log.h>

#include "audio_hw.h"
#include "audio_extn.h"
#include "platform.h"
#include "platform_api.h"
#include "voice.h"
#include "voice_extn.h"
#include "sec_audio.h"

#define SEC_OFFLOAD_EFFECT_LIB_PATH "/vendor/lib/soundfx/libaudioeffectoffload.so"
#define SEC_OFFLOAD_VSP_DEFAULT     1000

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

static struct pcm_config pcm_config_deep_buffer_wide_res = {
    .channels = 2,
    .rate = 48000,
    .period_size = 960,
    .period_count = 4,
    .format = PCM_FORMAT_S24_LE,
    .start_threshold = 240,
    .stop_threshold = INT_MAX,
    .avail_min = 0,
};

static struct pcm_config pcm_config_uhqa = {
    .channels = 2,
    .rate = 192000,
    .period_size = 3840,
    .period_count = 4,
    .format = PCM_FORMAT_S24_LE,
    .start_threshold = 0,
    .stop_threshold = 0,
    .avail_min = 0,
};

static struct pcm_config pcm_config_suhqa = {
    .channels = 2,
    .rate = 384000,
    .period_size = 7680,
    .period_count = 4,
    .format = PCM_FORMAT_S32_LE,
    .start_threshold = 0,
    .stop_threshold = 0,
    .avail_min = 0,
};

struct pcm_config pcm_config_primary = {
    .channels = 2,
    .rate = 48000,
    .period_size = 960,
    .period_count = 4,
    .format = PCM_FORMAT_S16_LE,
    .start_threshold = 240,
    .stop_threshold = INT_MAX,
    .avail_min = 0,
};

static struct pcm_config pcm_config_call_fwd = {
    .channels = 2,
    .rate = 48000,
    .period_size = 320,
    .period_count = 2,
    .format = PCM_FORMAT_S16_LE,
    .start_threshold = 80,
    .stop_threshold = INT_MAX,
    .avail_min = 0,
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
    sdev->cur_modem = 0;
    sdev->modem_usecase[0] = USECASE_VOICEMMODE1_CALL;
    sdev->modem_usecase[1] = USECASE_VOICEMMODE2_CALL;
    sdev->tty_mode_sim[0] = TTY_MODE_OFF;
    sdev->tty_mode_sim[1] = TTY_MODE_OFF;
    sdev->voice_device_info = -1;
    sdev->ext_samplerate = 48000;
    sdev->upscaler_mode = 0;
    sdev->need_update_upscaler = false;
    sdev->offload_vsp_param = SEC_OFFLOAD_VSP_DEFAULT;
    sdev->beamforming_mode = -1;
    sdev->mic_input_control_mode = -1;

    if (access(SEC_OFFLOAD_EFFECT_LIB_PATH, R_OK) == 0) {
        sdev->offload_effect_lib = dlopen(SEC_OFFLOAD_EFFECT_LIB_PATH, RTLD_NOW);
        if (!sdev->offload_effect_lib) {
            ALOGW("%s: dlopen failed for %s", __func__, SEC_OFFLOAD_EFFECT_LIB_PATH);
        } else {
            ALOGV("%s: dlopen successful for %s", __func__, SEC_OFFLOAD_EFFECT_LIB_PATH);
            sdev->effect_update_by_hal =
                    (void (*)(struct mixer *, unsigned int))dlsym(sdev->offload_effect_lib,
                                                                  "effect_update_by_hal");
            if (sdev->effect_update_by_hal)
                sdev->effect_update_by_hal(adev->mixer, 0);
        }
    }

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
        if (adev->sec_adev->offload_effect_lib) {
            dlclose(adev->sec_adev->offload_effect_lib);
            adev->sec_adev->offload_effect_lib = NULL;
            adev->sec_adev->effect_update_by_hal = NULL;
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
    int val = 0;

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

    if (str_parms_get_int(parms, "g_hw_display_rotation", &val) >= 0) {
        pthread_mutex_lock(&adev->lock);
        sec_update_soundbooster_rotation_info(adev, val);
        sec_set_soundbooster_rotation(out);
        pthread_mutex_unlock(&adev->lock);
    }

    if (str_parms_get_int(parms, "l_uhq_external_support_samplerate", &val) >= 0 && val > 0) {
        pthread_mutex_lock(&adev->lock);
        adev->sec_adev->ext_samplerate = (unsigned int)val;
        ALOGD("%s: ext device ext_samplerate is %u", __func__, adev->sec_adev->ext_samplerate);
        pthread_mutex_unlock(&adev->lock);
    }

    if (str_parms_get_int(parms, "l_uhq_update_format", &val) >= 0 &&
        str_parms_get_str(parms, "l_uhq_wide_resolution_enable", value, sizeof(value)) >= 0) {
        bool wide_res = (strcmp(value, "true") == 0);
        pthread_mutex_lock(&out->pre_lock);
        pthread_mutex_lock(&out->lock);
        pthread_mutex_unlock(&out->pre_lock);
        if ((val == 3 || val == 4) && out->sec_out &&
            ((int)out->format != val || out->sec_out->wide_res_enabled != wide_res)) {
            out->sec_out->wide_res_enabled = wide_res;
            sec_handle_uhq_configuration(out, val);
        }
        pthread_mutex_unlock(&out->lock);
    }

    if (str_parms_get_str(parms, "l_effect_upscaler_mode", value, sizeof(value)) >= 0) {
        val = atoi(value);
        pthread_mutex_lock(&adev->lock);
        if (val >= 0 && val <= 2) {
            adev->sec_adev->need_update_upscaler = true;
            adev->sec_adev->upscaler_mode = val;
        }
        pthread_mutex_unlock(&adev->lock);
    }
}

void sec_set_need_update_upscaler(struct audio_device *adev, bool update)
{
    if (!adev || !adev->sec_adev)
        return;
    adev->sec_adev->need_update_upscaler = update;
}

bool sec_get_need_update_upscaler(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return false;
    return adev->sec_adev->need_update_upscaler;
}

void sec_check_and_set_uhq_output_cfg(struct stream_out *out, int uhq_flag)
{
    if (!out)
        return;

    if (out->usecase != USECASE_AUDIO_PLAYBACK_DEEP_BUFFER) {
        if (is_offload_usecase(out->usecase)) {
            if (uhq_flag == 2) {
                out->sample_rate = 48000;
                out->bit_width = 24;
            } else if (uhq_flag == 1) {
                out->sample_rate = 192000;
                out->bit_width = 24;
            }
        }
        return;
    }

    if (uhq_flag == 1) {
        out->config = pcm_config_uhqa;
        out->format = AUDIO_FORMAT_PCM_24_BIT_PACKED;
        out->bit_width = 24;
    } else if (uhq_flag == 2) {
        out->config = pcm_config_deep_buffer_wide_res;
        out->format = AUDIO_FORMAT_PCM_24_BIT_PACKED;
        out->bit_width = 24;
    } else if (uhq_flag == 3) {
        out->config = pcm_config_suhqa;
        out->format = AUDIO_FORMAT_PCM_32_BIT;
        out->bit_width = 32;
    }
}

void sec_update_uhq_output_stream(struct stream_out *out, int uhq_flag)
{
    struct audio_device *adev;
    bool is_deep_buf;

    if (!out || !out->dev || !out->dev->sec_adev || !out->sec_out)
        return;

    adev = out->dev;
    is_deep_buf = (out->usecase == USECASE_AUDIO_PLAYBACK_DEEP_BUFFER);

    ALOGD("%s(%s): uhq_flag %d", __func__, use_case_table[out->usecase], uhq_flag);

    pthread_mutex_lock(&out->lock);
    pthread_mutex_lock(&adev->lock);

    if (is_deep_buf) {
        sec_check_and_set_uhq_output_cfg(out, uhq_flag);
        out->hal_ip_format = out->format;
        out->hal_op_format = out->format;
        out->sample_rate = out->config.rate;
    } else if (is_offload_usecase(out->usecase)) {
        sec_check_and_set_uhq_output_cfg(out, uhq_flag);
    }

    if (out->sec_out->uhq_flag != uhq_flag) {
        out->sec_out->uhq_flag = uhq_flag;
        if (is_offload_usecase(out->usecase))
            adev->sec_adev->need_update_upscaler = true;

        if (is_deep_buf && out->pcm && !out->standby) {
            ALOGD("%s: force pcm close output usecase(%s)", __func__,
                  use_case_table[out->usecase]);
            pcm_close(out->pcm);
            out->pcm = NULL;
            out->sec_out->pcm_reconfig = true;
        }
    }

    pthread_mutex_unlock(&adev->lock);
    pthread_mutex_unlock(&out->lock);
}

void sec_handle_uhq_configuration(struct stream_out *out, int format)
{
    int uhq_flag = 0;

    if (!out || !out->dev || !out->dev->sec_adev || !out->sec_out)
        return;

    if (format == 4 &&
        compare_device_type(&out->device_list, AUDIO_DEVICE_OUT_HDMI) &&
        (out->flags & AUDIO_OUTPUT_FLAG_DIRECT_PCM)) {
        unsigned int ch = out->config.channels;
        out->format = AUDIO_FORMAT_PCM_24_BIT_PACKED;
        out->config.format = PCM_FORMAT_S24_LE;
        out->sec_out->pcm_reconfig = true;
        if (ch > 0 && ch <= 8) {
            out->config.period_count = 2;
            out->config.period_size = 0x2d00 / (ch * 2);
        }
        out->config.rate = out->dev->sec_adev->ext_samplerate;
        return;
    }

    if (format == 4)
        uhq_flag = out->sec_out->wide_res_enabled ? 2 : 1;
    else if (format == 3)
        uhq_flag = 3;

    pthread_mutex_unlock(&out->lock);
    sec_update_uhq_output_stream(out, uhq_flag);
    pthread_mutex_lock(&out->lock);
}

void sec_apply_upscaler_mixer(struct audio_device *adev, bool is_offload)
{
    struct listnode *node;
    struct stream_out *offload_out = NULL;
    int upscaler_val = 0;

    if (!adev || !adev->sec_adev || !adev->sec_adev->need_update_upscaler)
        return;

    list_for_each(node, &adev->active_outputs_list) {
        streams_output_ctxt_t *ctxt = node_to_item(node, streams_output_ctxt_t, list);
        if (ctxt->output && ctxt->output->usecase == USECASE_AUDIO_PLAYBACK_OFFLOAD) {
            offload_out = ctxt->output;
            break;
        }
    }

    if (!offload_out)
        return;

    if (!is_offload) {
        upscaler_val = adev->sec_adev->upscaler_mode;
    } else {
        if (offload_out->app_type_cfg.sample_rate == 192000)
            upscaler_val = 1;
        else
            upscaler_val = (offload_out->app_type_cfg.app_type == 0x11135) ? 2 : 0;
    }

    ALOGD("%s: set mixer value UPSCALER %d", __func__, upscaler_val);
    sec_set_mixer_value_int(adev, "UPSCALER", upscaler_val);
    adev->sec_adev->need_update_upscaler = false;
}

int sec_set_mixer_value_int(struct audio_device *adev, const char *ctl_name, int val)
{
    struct mixer_ctl *ctl;

    if (!adev || !adev->mixer || !ctl_name)
        return -EINVAL;

    ctl = mixer_get_ctl_by_name(adev->mixer, ctl_name);
    if (!ctl) {
        ALOGE("%s: Failed to get %s", __func__, ctl_name);
        return -EINVAL;
    }

    ALOGV("%s: set %s as %d", __func__, ctl_name, val);
    return mixer_ctl_set_value(ctl, 0, val);
}

static bool sec_is_headset_out_device_type(struct listnode *device_list)
{
    return compare_device_type(device_list, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
           compare_device_type(device_list, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
           compare_device_type(device_list, AUDIO_DEVICE_OUT_USB_HEADSET) ||
           compare_device_type(device_list, AUDIO_DEVICE_OUT_USB_DEVICE);
}

static int sec_voice_get_device_type(struct listnode *device_list)
{
    int dev_type = -1;

    if (!device_list)
        return -1;

    if (is_audio_out_device_type(device_list)) {
        if (is_single_device_type_equal(device_list, AUDIO_DEVICE_OUT_SPEAKER))
            dev_type = 1;
        else if (sec_is_headset_out_device_type(device_list))
            dev_type = 2;
        else if (is_sco_out_device_type(device_list))
            dev_type = 3;
        else if (is_single_device_type_equal(device_list, AUDIO_DEVICE_OUT_EARPIECE))
            dev_type = 4;
        else
            dev_type = 0;
    }

    ALOGI("%s: device 0x%x device_type = [%d]", __func__,
          get_device_types(device_list), dev_type);
    return dev_type;
}

int sec_voice_set_device_info(struct audio_device *adev, struct listnode *device_list)
{
    int dev_type;
    int ret;

    if (!adev || !adev->sec_adev || !device_list)
        return -EINVAL;

    dev_type = sec_voice_get_device_type(device_list);
    if (dev_type < 0) {
        ALOGE("%s: Invalid device type 0x%x", __func__, get_device_types(device_list));
        return -EINVAL;
    }

    if (adev->sec_adev->voice_device_info == dev_type) {
        ALOGD("%s: skip device info mixer setting", __func__);
        return 0;
    }

    ALOGD("%s: Setting device info mixer value %d", __func__, dev_type);
    ret = sec_set_mixer_value_int(adev, "Voice Device Info", dev_type);
    adev->sec_adev->voice_device_info = dev_type;
    return ret;
}

void sec_voice_reset_device_info(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return;

    adev->sec_adev->voice_device_info = -1;
}

int sec_voice_set_rx_mute(struct audio_device *adev, bool mute)
{
    int ret = 0;

    if (!adev || !adev->sec_adev)
        return -EINVAL;

    adev->sec_adev->all_sound_mute = mute;
    if (adev->mode == AUDIO_MODE_IN_CALL) {
        ret = platform_set_device_mute(adev->platform, mute, "rx");
        ALOGD("%s: set as %s (%d)", __func__, mute ? "mute" : "unmute", ret);
    }
    return ret;
}

int sec_platform_set_nb_quality(struct audio_device *adev, bool enable)
{
    if (!adev)
        return -EINVAL;

    ALOGV("%s: state = %d", __func__, enable);
    sec_set_mixer_value_int(adev, "NB Mode", enable ? 1 : 0);
    return 0;
}

bool sec_add_specific_backend_name(struct audio_device *adev, char *mixer_path,
                                   size_t max_len, snd_device_t snd_device, int uc_type)
{
    struct sec_audio_device *sdev;
    int tty_mode;

    if (!adev || !adev->sec_adev || !mixer_path || max_len == 0)
        return false;

    if (uc_type != VOICE_CALL && uc_type != VOIP_CALL)
        return false;

    sdev = adev->sec_adev;
    tty_mode = (sdev->cur_modem < 2) ? sdev->tty_mode_sim[sdev->cur_modem] : adev->voice.tty_mode;

    if (tty_mode != TTY_MODE_VCO && tty_mode != TTY_MODE_HCO)
        return false;

    if (!audio_extn_usb_connected(NULL))
        return false;

    switch (snd_device) {
    case SND_DEVICE_OUT_CALL_TTY_HANDSET:
    case SND_DEVICE_OUT_CALL_TTY_USB_HEADSET:
    case SND_DEVICE_OUT_CALL_TTY_FULL:
    case SND_DEVICE_OUT_WIFI_CALL_TTY_HANDSET:
    case SND_DEVICE_OUT_WIFI_CALL_TTY_USB_HEADSET:
    case SND_DEVICE_OUT_WIFI_CALL_TTY_FULL:
        strlcat(mixer_path, " ", max_len);
        strlcat(mixer_path, (tty_mode == TTY_MODE_VCO) ? "usb-headphones" : "usb-hco", max_len);
        return true;
    default:
        return false;
    }
}

int sec_voice_set_parameters(struct audio_device *adev, struct str_parms *parms)
{
    struct sec_audio_device *sdev;
    char value[64] = {0};
    int val = 0;

    if (!adev || !adev->sec_adev || !parms)
        return 0;

    sdev = adev->sec_adev;

    if (str_parms_get_str(parms, "l_all_sound_mute_enable", value, sizeof(value)) >= 0) {
        bool mute = (strcmp(value, "true") == 0);
        ALOGI("%s: all_sound_mute = %d", __func__, mute);
        sec_voice_set_rx_mute(adev, mute);
    }

    if (str_parms_get_str(parms, "l_screen_call", value, sizeof(value)) >= 0) {
        bool mute = (strcmp(value, "on") == 0);
        ALOGI("%s: mute voice rx for call screen = %d", __func__, mute);
        sec_voice_set_rx_mute(adev, mute);
    }

    if (str_parms_get_str(parms, "l_call_nb_quality_enable", value, sizeof(value)) >= 0) {
        bool enable = (strcmp(value, "true") == 0);
        if (sdev->nb_quality != enable) {
            sdev->nb_quality = enable;
            if (voice_is_in_call(adev))
                sec_platform_set_nb_quality(adev, enable);
        }
    }

    if (str_parms_get_str(parms, "tty_mode", value, sizeof(value)) >= 0) {
        char sim2_val[16] = {0};
        int sim_idx = (str_parms_get_str(parms, "sim2", sim2_val, sizeof(sim2_val)) >= 0) ? 1 : 0;
        int tty_mode = -1;

        str_parms_del(parms, "tty_mode");
        if (strcmp(value, "tty_off") == 0)
            tty_mode = TTY_MODE_OFF;
        else if (strcmp(value, "tty_vco") == 0)
            tty_mode = TTY_MODE_VCO;
        else if (strcmp(value, "tty_hco") == 0)
            tty_mode = TTY_MODE_HCO;
        else if (strcmp(value, "tty_full") == 0)
            tty_mode = TTY_MODE_FULL;

        if (tty_mode >= 0 && tty_mode != sdev->tty_mode_sim[sim_idx]) {
            sdev->tty_mode_sim[sim_idx] = tty_mode;
            adev->voice.tty_mode = tty_mode;
            adev->acdb_settings = (adev->acdb_settings & TTY_MODE_CLEAR) | tty_mode;
            ALOGI("%s: TTY mode[%d] = %s", __func__, sim_idx, value);
            if (voice_is_call_state_active(adev)) {
                voice_update_devices_for_all_voice_usecases(adev);
            } else if (sdev->voip_wifi && adev->mode == AUDIO_MODE_IN_COMMUNICATION) {
                select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
            }
        }
    }

    if (str_parms_get_str(parms, "g_call_band", value, sizeof(value)) >= 0) {
        int prev_band = sdev->call_band;
        str_parms_del(parms, "g_call_band");

        if (strcmp(value, "swb") == 0)
            sdev->call_band = 2;
        else if (strcmp(value, "wb") == 0)
            sdev->call_band = 1;
        else if (strcmp(value, "nb") == 0)
            sdev->call_band = 0;

        if (str_parms_get_str(parms, "g_call_ims_codec_type", value, sizeof(value)) >= 0 &&
            strcmp(value, "evs") == 0) {
            sdev->call_band = 2;
        }

        if (prev_band != sdev->call_band) {
            ALOGI("%s: call_band changed %d -> %d", __func__, prev_band, sdev->call_band);
            if (voice_is_in_call(adev) && sdev->cur_modem < 2)
                select_devices(adev, sdev->modem_usecase[sdev->cur_modem]);
            else if (sdev->voip_wifi)
                select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
        }
    }

    if (str_parms_get_str(parms, "g_call_ringbacktone_state", value, sizeof(value)) >= 0) {
        str_parms_del(parms, "g_call_ringbacktone_state");
        if (strcmp(value, "on") == 0)
            sdev->ringbacktone = true;
        else if (strcmp(value, "off") == 0)
            sdev->ringbacktone = false;

        if (voice_is_in_call(adev))
            voice_set_volume(adev, adev->voice.volume);
    }

    if (str_parms_get_str(parms, "g_effect_dv_adapt_sound", value, sizeof(value)) >= 0) {
        str_parms_del(parms, "g_effect_dv_adapt_sound");
        ALOGI("%s: DHA = %s", __func__, value);
        sec_voice_set_dha_data(adev, value, 2);
    }

    if (str_parms_get_str(parms, "l_effect_dv_adapt_sound_call_param",
                          value, sizeof(value)) >= 0) {
        sdev->dha_call_param_enabled = (strcmp(value, "true") == 0);
    }

    if (str_parms_get_int(parms, "g_call_state", &val) >= 0) {
        bool ap_call_changed = false;
        ALOGI("%s: g_call_state = 0x%x", __func__, val);

        if (val & 0x0f) {
            if (val & 0x02) {
                if (!sdev->csvt_mode)
                    sdev->real_call = true;
            } else if (val & 0x01) {
                sdev->real_call = false;
            }
        }

        if (val & 0xf0) {
            if (val & 0x20) {
                sdev->voip_wifi = true;
                if (sdev->csvt_mode) {
                    sdev->csvt_mode = false;
                    ap_call_changed = true;
                }
            } else if (val & 0x10) {
                sdev->voip_wifi = false;
            }
        }

        if (val & 0xf000) {
            if (val & 0x2000) {
                sdev->csvt_mode = true;
                if (sdev->voip_wifi) {
                    sdev->voip_wifi = false;
                    ap_call_changed = true;
                }
            } else {
                sdev->csvt_mode = false;
            }
        }

        if (ap_call_changed && adev->mode == AUDIO_MODE_IN_COMMUNICATION &&
            voice_extn_compress_voip_is_active(adev)) {
            select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
        }

        if (val & 0xf0000)
            sdev->fmc_mode = ((val & 0x20000) != 0);

        str_parms_del(parms, "g_call_state");
    }

    if (str_parms_get_int(parms, "g_call_sim_slot", &val) >= 0) {
        unsigned int new_modem = sdev->cur_modem;
        char vsid_prop[PROPERTY_VALUE_MAX] = {0};

        ALOGI("%s: g_call_sim_slot = 0x%x", __func__, val);
        str_parms_del(parms, "g_call_sim_slot");

        if (val == 0x10) {
            if (voice_is_in_call(adev))
                new_modem = (sdev->cur_modem == 0) ? 1 : 0;
        } else {
            property_get("vendor.gsm.current.vsid", vsid_prop, "");
            if (strchr(vsid_prop, ',') != NULL)
                sscanf(vsid_prop, "%d,%d", &sdev->vsid_map[0], &sdev->vsid_map[1]);

            if (val == 1)
                new_modem = 0;
            else if (val == 2)
                new_modem = 1;

            if (sdev->vsid_map[0] != 0 && sdev->vsid_map[1] == 0)
                new_modem = (new_modem == 0) ? 1 : 0;
        }

        if (sdev->cur_modem != new_modem) {
            if (!voice_is_in_call(adev)) {
                sdev->cur_modem = new_modem;
            } else if (val & 0x10) {
                voice_stop_call(adev);
                sdev->cur_modem = new_modem;
                voice_start_call(adev);
            } else {
                ALOGW("%s: skip changing cur_modem to cp%u during call",
                      __func__, new_modem + 1);
            }
        }
    }

    if (str_parms_get_str(parms, "g_call_extra_volume_enable", value, sizeof(value)) >= 0) {
        bool enable = (strcmp(value, "true") == 0);
        if (sdev->extra_volume != enable) {
            sdev->extra_volume = enable;
            if (sdev->voip_wifi)
                select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
            if (voice_is_call_state_active(adev) && sdev->cur_modem < 2) {
                select_devices(adev, sdev->modem_usecase[sdev->cur_modem]);
                if (adev->primary_output &&
                    compare_device_type(&adev->primary_output->device_list,
                                        AUDIO_DEVICE_OUT_EARPIECE)) {
                    voice_set_volume(adev, adev->voice.volume);
                }
            }
        }
    }

    if (str_parms_get_str(parms, "l_call_voip_extra_volume_enable", value, sizeof(value)) >= 0) {
        bool enable = (strcmp(value, "true") == 0);
        if (sdev->voip_extra_volume != enable) {
            sdev->voip_extra_volume = enable;
            if (voice_extn_compress_voip_is_active(adev) &&
                !sdev->voip_wifi && !sdev->fmc_mode && !sdev->csvt_mode) {
                select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
            }
        }
    }

    return 0;
}

void sec_get_parameters(struct audio_device *adev, struct str_parms *query,
                        struct str_parms *reply)
{
    struct sec_audio_device *sdev;
    char value[64] = {0};

    if (!adev || !adev->sec_adev || !query || !reply)
        return;

    sdev = adev->sec_adev;

    if (str_parms_get_str(query, "l_dual_speaker_amp_left_power_enable",
                          value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "l_dual_speaker_amp_left_power_enable",
                          sdev->dual_spk_left_power_enabled ? "true" : "false");
        str_parms_del(query, "l_dual_speaker_amp_left_power_enable");
    }

    if (str_parms_get_str(query, "HACSetting", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "HACSetting", adev->voice.hac ? "ON" : "OFF");
    }

    if (str_parms_get_str(query, "g_call_ringbacktone_state", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "g_call_ringbacktone_state",
                          sdev->ringbacktone ? "on" : "off");
    }

    if (str_parms_get_str(query, "l_all_sound_mute_enable", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "l_all_sound_mute_enable",
                          sdev->all_sound_mute ? "true" : "false");
    }

    if (str_parms_get_str(query, "l_call_nb_quality_enable", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "l_call_nb_quality_enable",
                          sdev->nb_quality ? "true" : "false");
    }

    if (str_parms_get_str(query, "l_call_voip_extra_volume_enable", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "l_call_voip_extra_volume_enable",
                          sdev->voip_extra_volume ? "true" : "false");
    }

    if (str_parms_get_str(query, "l_effect_soundbooster_dsp_support", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "l_effect_soundbooster_dsp_support", "true");
    }

    if (str_parms_get_str(query, "g_record_tx_inversion", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "g_record_tx_inversion",
                          sdev->record_tx_inversion ? "true" : "false");
    }

    if (str_parms_get_str(query, "g_record_conversation_energy_key",
                          value, sizeof(value)) >= 0) {
        unsigned int energy = 0;
        if (!adev->mic_muted && adev->mixer) {
            struct mixer_ctl *ctl = mixer_get_ctl_by_name(adev->mixer, "VoiceTrackInfo");
            if (ctl)
                energy = (unsigned int)mixer_ctl_get_value(ctl, 0);
            else
                ALOGE("%s: Failed to get VoiceTrackInfo", __func__);
        }
        str_parms_add_int(reply, "left", (int)(energy >> 16));
        str_parms_add_int(reply, "right", (int)(energy & 0xffff));
    }

    if (str_parms_get_str(query, "l_mic_input_control_mode", value, sizeof(value)) >= 0) {
        int mode = (sdev->mic_input_control_mode <= 9) ? sdev->mic_input_control_mode : -1;
        str_parms_add_int(reply, "l_mic_input_control_mode", mode);
    }

    if (str_parms_get_str(query, "l_mic_input_control_mode_2mic", value, sizeof(value)) >= 0) {
        int mode = (sdev->mic_input_control_mode >= 10) ? (sdev->mic_input_control_mode - 10) : -1;
        str_parms_add_int(reply, "l_mic_input_control_mode_2mic", mode);
    }

    if (str_parms_get_str(query, "l_call_nc_booster_enable", value, sizeof(value)) >= 0) {
        str_parms_add_int(reply, "l_call_nc_booster_enable", sdev->nc_booster_mode);
    }

    if (str_parms_get_str(query, "g_call_forwarding_enable", value, sizeof(value)) >= 0) {
        str_parms_add_str(reply, "g_call_forwarding_enable",
                          sdev->call_forwarding ? "true" : "false");
    }
}

static int sec_get_active_tty_mode(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return TTY_MODE_OFF;

    if (adev->sec_adev->cur_modem < 2 &&
        adev->sec_adev->tty_mode_sim[adev->sec_adev->cur_modem] != TTY_MODE_OFF)
        return adev->sec_adev->tty_mode_sim[adev->sec_adev->cur_modem];

    return adev->voice.tty_mode;
}

snd_device_t sec_platform_get_output_snd_device_for_call(struct audio_device *adev,
                                                         struct listnode *devices)
{
    struct sec_audio_device *sdev;
    snd_device_t snd_device = SND_DEVICE_NONE;
    bool is_evs;
    int tty_mode;

    if (!adev || !adev->sec_adev || !devices)
        return SND_DEVICE_NONE;

    sdev = adev->sec_adev;
    is_evs = (sdev->call_band == 2);
    tty_mode = sec_get_active_tty_mode(adev);

    if (compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
        compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
        compare_device_type(devices, AUDIO_DEVICE_OUT_LINE)) {
        if (tty_mode != TTY_MODE_OFF) {
            switch (tty_mode) {
            case TTY_MODE_FULL:
                snd_device = SND_DEVICE_OUT_CALL_TTY_FULL;
                break;
            case TTY_MODE_VCO:
                snd_device = SND_DEVICE_OUT_CALL_TTY_HEADSET;
                break;
            case TTY_MODE_HCO:
                snd_device = SND_DEVICE_OUT_CALL_TTY_HANDSET;
                break;
            default:
                break;
            }
        }
        if (snd_device == SND_DEVICE_NONE)
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_HEADSET_EVS : SND_DEVICE_OUT_CALL_HEADSET;
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
               compare_device_type(devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
        if (tty_mode != TTY_MODE_OFF) {
            switch (tty_mode) {
            case TTY_MODE_FULL:
                snd_device = SND_DEVICE_OUT_CALL_TTY_FULL;
                break;
            case TTY_MODE_VCO:
                snd_device = SND_DEVICE_OUT_CALL_TTY_USB_HEADSET;
                break;
            case TTY_MODE_HCO:
                snd_device = SND_DEVICE_OUT_CALL_TTY_HANDSET;
                break;
            default:
                break;
            }
        }
        if (snd_device == SND_DEVICE_NONE) {
            if (audio_extn_usb_is_capture_supported())
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_USB_HEADSET_EVS
                                    : SND_DEVICE_OUT_CALL_USB_HEADSET;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_USB_HEADPHONE_EVS
                                    : SND_DEVICE_OUT_CALL_USB_HEADPHONE;
        }
    } else if (is_sco_out_device_type(devices)) {
        if (adev->bt_wb_speech_enabled) {
            if (!adev->bluetooth_nrec)
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K_EVS
                                    : SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_BT_HEADSET_16K_EVS
                                    : SND_DEVICE_OUT_CALL_BT_HEADSET_16K;
        } else {
            if (!adev->bluetooth_nrec)
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_EVS
                                    : SND_DEVICE_OUT_CALL_BT_HEADSET_NREC;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_CALL_BT_HEADSET_EVS
                                    : SND_DEVICE_OUT_CALL_BT_HEADSET;
        }
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER) ||
               compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
        if (sdev->extra_volume)
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_SPEAKER_EX_EVS
                                : SND_DEVICE_OUT_CALL_SPEAKER_EX;
        else
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_SPEAKER_EVS
                                : SND_DEVICE_OUT_CALL_SPEAKER;
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_EARPIECE)) {
        if (adev->voice.hac)
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_HANDSET_HAC_EVS
                                : SND_DEVICE_OUT_CALL_HANDSET_HAC;
        else if (sdev->extra_volume)
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_HANDSET_EX_EVS
                                : SND_DEVICE_OUT_CALL_HANDSET_EX;
        else
            snd_device = is_evs ? SND_DEVICE_OUT_CALL_HANDSET_EVS
                                : SND_DEVICE_OUT_CALL_HANDSET;
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_HEARING_AID)) {
        snd_device = SND_DEVICE_OUT_VOICE_HEARING_AID;
    }

    return snd_device;
}

snd_device_t sec_platform_get_output_snd_device_for_voip(struct audio_device *adev,
                                                         struct listnode *devices)
{
    struct sec_audio_device *sdev;
    snd_device_t snd_device = SND_DEVICE_NONE;
    bool is_evs;
    int tty_mode;

    if (!adev || !adev->sec_adev || !devices)
        return SND_DEVICE_NONE;

    sdev = adev->sec_adev;
    is_evs = (sdev->call_band == 2);
    tty_mode = sec_get_active_tty_mode(adev);

    if (sdev->voip_wifi) {
        if (compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
            compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
            compare_device_type(devices, AUDIO_DEVICE_OUT_LINE)) {
            if (tty_mode == TTY_MODE_FULL)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_FULL;
            else if (tty_mode == TTY_MODE_VCO)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_HEADSET;
            else if (tty_mode == TTY_MODE_HCO)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_HANDSET;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_HEADSET_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_HEADSET;
        } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
                   compare_device_type(devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
            if (tty_mode == TTY_MODE_FULL)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_FULL;
            else if (tty_mode == TTY_MODE_VCO)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_USB_HEADSET;
            else if (tty_mode == TTY_MODE_HCO)
                snd_device = SND_DEVICE_OUT_WIFI_CALL_TTY_HANDSET;
            else if (audio_extn_usb_is_capture_supported())
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_USB_HEADSET_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_USB_HEADSET;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_USB_HEADPHONE_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_USB_HEADPHONE;
        } else if (is_sco_out_device_type(devices)) {
            if (adev->bt_wb_speech_enabled) {
                if (!adev->bluetooth_nrec)
                    snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K_EVS
                                        : SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K;
                else
                    snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K_EVS
                                        : SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K;
            } else {
                if (!adev->bluetooth_nrec)
                    snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_EVS
                                        : SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC;
                else
                    snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_EVS
                                        : SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET;
            }
        } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER) ||
                   compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
            if (sdev->extra_volume)
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_SPEAKER_EX_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_SPEAKER_EX;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_SPEAKER_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_SPEAKER;
        } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_EARPIECE)) {
            if (adev->voice.hac)
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_HANDSET_HAC_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_HANDSET_HAC;
            else if (sdev->extra_volume)
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_HANDSET_EX_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_HANDSET_EX;
            else
                snd_device = is_evs ? SND_DEVICE_OUT_WIFI_CALL_HANDSET_EVS
                                    : SND_DEVICE_OUT_WIFI_CALL_HANDSET;
        }
        return snd_device;
    }

    if (compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
        compare_device_type(devices, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
        compare_device_type(devices, AUDIO_DEVICE_OUT_LINE)) {
        snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_HEADSET
                                    : SND_DEVICE_OUT_VOIP_COMM_HEADSET;
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
               compare_device_type(devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
        if (audio_extn_usb_is_capture_supported())
            snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_USB_HEADSET
                                        : SND_DEVICE_OUT_VOIP_COMM_USB_HEADSET;
        else
            snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_USB_HEADPHONE
                                        : SND_DEVICE_OUT_VOIP_COMM_USB_HEADPHONE;
    } else if (is_sco_out_device_type(devices)) {
        if (adev->bt_wb_speech_enabled) {
            if (!adev->bluetooth_nrec)
                snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_NREC_16K
                                            : SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_NREC_16K;
            else
                snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_16K
                                            : SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_16K;
        } else {
            if (!adev->bluetooth_nrec)
                snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_NREC
                                            : SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_NREC;
            else
                snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET
                                            : SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET;
        }
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER) ||
               compare_device_type(devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
        if (sdev->fmc_mode)
            snd_device = SND_DEVICE_OUT_VOIP_FMC_SPEAKER;
        else if (sdev->voip_extra_volume)
            snd_device = SND_DEVICE_OUT_VOIP_COMM_SPEAKER_EX;
        else
            snd_device = SND_DEVICE_OUT_VOIP_COMM_SPEAKER;
    } else if (compare_device_type(devices, AUDIO_DEVICE_OUT_EARPIECE)) {
        if (adev->voice.hac)
            snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_HANDSET_HAC
                                        : SND_DEVICE_OUT_VOIP_COMM_HANDSET_HAC;
        else
            snd_device = sdev->fmc_mode ? SND_DEVICE_OUT_VOIP_FMC_HANDSET
                                        : SND_DEVICE_OUT_VOIP_COMM_HANDSET;
    }

    return snd_device;
}

snd_device_t sec_platform_get_input_snd_device_for_call(struct audio_device *adev,
                                                        struct listnode *out_devices)
{
    struct sec_audio_device *sdev;
    snd_device_t snd_device = SND_DEVICE_NONE;
    bool is_evs;
    int tty_mode;

    if (!adev || !adev->sec_adev || !out_devices)
        return SND_DEVICE_NONE;

    sdev = adev->sec_adev;
    is_evs = (sdev->call_band == 2);
    tty_mode = sec_get_active_tty_mode(adev);

    if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
        compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
        compare_device_type(out_devices, AUDIO_DEVICE_OUT_LINE)) {
        if (tty_mode != TTY_MODE_OFF) {
            switch (tty_mode) {
            case TTY_MODE_FULL:
                return SND_DEVICE_IN_CALL_TTY_FULL_MIC;
            case TTY_MODE_VCO:
                return SND_DEVICE_IN_CALL_TTY_VCO_MIC;
            case TTY_MODE_HCO:
                return SND_DEVICE_IN_CALL_TTY_HEADSET_MIC;
            default:
                break;
            }
        }
        if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADSET))
            snd_device = is_evs ? SND_DEVICE_IN_CALL_HEADSET_MIC_EVS
                                : SND_DEVICE_IN_CALL_HEADSET_MIC;
        else
            snd_device = is_evs ? SND_DEVICE_IN_CALL_HEADPHONE_MIC_EVS
                                : SND_DEVICE_IN_CALL_HEADPHONE_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
               compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
        if (tty_mode != TTY_MODE_OFF) {
            switch (tty_mode) {
            case TTY_MODE_FULL:
                return SND_DEVICE_IN_CALL_TTY_USB_FULL_MIC;
            case TTY_MODE_VCO:
                return SND_DEVICE_IN_CALL_TTY_USB_VCO_MIC;
            case TTY_MODE_HCO:
                return SND_DEVICE_IN_CALL_TTY_USB_HEADSET_MIC;
            default:
                break;
            }
        }
        if (audio_extn_usb_is_capture_supported())
            snd_device = is_evs ? SND_DEVICE_IN_CALL_USB_HEADSET_MIC_EVS
                                : SND_DEVICE_IN_CALL_USB_HEADSET_MIC;
        else
            snd_device = is_evs ? SND_DEVICE_IN_CALL_USB_HEADPHONE_MIC_EVS
                                : SND_DEVICE_IN_CALL_USB_HEADPHONE_MIC;
    } else if (is_sco_out_device_type(out_devices)) {
        if (adev->bt_wb_speech_enabled) {
            if (!adev->bluetooth_nrec)
                snd_device = is_evs ? SND_DEVICE_IN_CALL_BT_MIC_NREC_16K_EVS
                                    : SND_DEVICE_IN_CALL_BT_MIC_NREC_16K;
            else
                snd_device = is_evs ? SND_DEVICE_IN_CALL_BT_MIC_16K_EVS
                                    : SND_DEVICE_IN_CALL_BT_MIC_16K;
        } else {
            if (!adev->bluetooth_nrec)
                snd_device = is_evs ? SND_DEVICE_IN_CALL_BT_MIC_NREC_EVS
                                    : SND_DEVICE_IN_CALL_BT_MIC_NREC;
            else
                snd_device = is_evs ? SND_DEVICE_IN_CALL_BT_MIC_EVS
                                    : SND_DEVICE_IN_CALL_BT_MIC;
        }
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER) ||
               compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
        snd_device = is_evs ? SND_DEVICE_IN_CALL_SPEAKER_MIC_EVS
                            : SND_DEVICE_IN_CALL_SPEAKER_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_EARPIECE)) {
        snd_device = is_evs ? SND_DEVICE_IN_CALL_HANDSET_MIC_EVS
                            : SND_DEVICE_IN_CALL_HANDSET_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_HEARING_AID)) {
        snd_device = SND_DEVICE_IN_VOICE_HEARING_AID;
    }

    return snd_device;
}

snd_device_t sec_platform_get_input_snd_device_for_voip(struct audio_device *adev,
                                                        struct listnode *out_devices)
{
    struct sec_audio_device *sdev;
    snd_device_t snd_device = SND_DEVICE_NONE;
    bool is_evs;
    int tty_mode;

    if (!adev || !adev->sec_adev || !out_devices)
        return SND_DEVICE_NONE;

    sdev = adev->sec_adev;
    is_evs = (sdev->call_band == 2);
    tty_mode = sec_get_active_tty_mode(adev);

    if (sdev->voip_wifi) {
        if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADSET) ||
            compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
            compare_device_type(out_devices, AUDIO_DEVICE_OUT_LINE)) {
            if (tty_mode == TTY_MODE_FULL)
                return SND_DEVICE_IN_WIFI_CALL_TTY_FULL_MIC;
            else if (tty_mode == TTY_MODE_VCO)
                return SND_DEVICE_IN_WIFI_CALL_TTY_VCO_MIC;
            else if (tty_mode == TTY_MODE_HCO)
                return SND_DEVICE_IN_WIFI_CALL_TTY_HEADSET_MIC;
            if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADSET))
                return is_evs ? SND_DEVICE_IN_WIFI_CALL_HEADSET_MIC_EVS
                              : SND_DEVICE_IN_WIFI_CALL_HEADSET_MIC;
            return is_evs ? SND_DEVICE_IN_WIFI_CALL_HEADPHONE_MIC_EVS
                          : SND_DEVICE_IN_WIFI_CALL_HEADPHONE_MIC;
        } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
                   compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
            if (tty_mode == TTY_MODE_FULL)
                return SND_DEVICE_IN_WIFI_CALL_TTY_USB_FULL_MIC;
            else if (tty_mode == TTY_MODE_VCO)
                return SND_DEVICE_IN_WIFI_CALL_TTY_USB_VCO_MIC;
            else if (tty_mode == TTY_MODE_HCO)
                return SND_DEVICE_IN_WIFI_CALL_TTY_USB_HEADSET_MIC;
            if (audio_extn_usb_is_capture_supported())
                return is_evs ? SND_DEVICE_IN_WIFI_CALL_USB_HEADSET_MIC_EVS
                              : SND_DEVICE_IN_WIFI_CALL_USB_HEADSET_MIC;
            return is_evs ? SND_DEVICE_IN_WIFI_CALL_USB_HEADPHONE_MIC_EVS
                          : SND_DEVICE_IN_WIFI_CALL_USB_HEADPHONE_MIC;
        } else if (is_sco_out_device_type(out_devices)) {
            if (adev->bt_wb_speech_enabled) {
                if (!adev->bluetooth_nrec)
                    return is_evs ? SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K_EVS
                                  : SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K;
                return is_evs ? SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K_EVS
                              : SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K;
            }
            if (!adev->bluetooth_nrec)
                return is_evs ? SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_EVS
                              : SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC;
            return is_evs ? SND_DEVICE_IN_WIFI_CALL_BT_MIC_EVS
                          : SND_DEVICE_IN_WIFI_CALL_BT_MIC;
        } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER) ||
                   compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
            return is_evs ? SND_DEVICE_IN_WIFI_CALL_SPEAKER_MIC_EVS
                          : SND_DEVICE_IN_WIFI_CALL_SPEAKER_MIC;
        } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_EARPIECE)) {
            return is_evs ? SND_DEVICE_IN_WIFI_CALL_HANDSET_MIC_EVS
                          : SND_DEVICE_IN_WIFI_CALL_HANDSET_MIC;
        }
        return SND_DEVICE_NONE;
    }

    if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADSET)) {
        snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_HEADSET_MIC
                                    : SND_DEVICE_IN_VOIP_COMM_HEADSET_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_WIRED_HEADPHONE) ||
               compare_device_type(out_devices, AUDIO_DEVICE_OUT_LINE)) {
        snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_HEADPHONE_MIC
                                    : SND_DEVICE_IN_VOIP_COMM_HEADPHONE_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_DEVICE) ||
               compare_device_type(out_devices, AUDIO_DEVICE_OUT_USB_HEADSET)) {
        if (audio_extn_usb_is_capture_supported())
            snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_USB_HEADSET_MIC
                                        : SND_DEVICE_IN_VOIP_COMM_USB_HEADSET_MIC;
        else
            snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_USB_HEADPHONE_MIC
                                        : SND_DEVICE_IN_VOIP_COMM_USB_HEADPHONE_MIC;
    } else if (is_sco_out_device_type(out_devices)) {
        if (adev->bt_wb_speech_enabled) {
            if (!adev->bluetooth_nrec)
                snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_BT_MIC_NREC_16K
                                            : SND_DEVICE_IN_VOIP_COMM_BT_MIC_NREC_16K;
            else
                snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_BT_MIC_16K
                                            : SND_DEVICE_IN_VOIP_COMM_BT_MIC_16K;
        } else {
            if (!adev->bluetooth_nrec)
                snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_BT_MIC_NREC
                                            : SND_DEVICE_IN_VOIP_COMM_BT_MIC_NREC;
            else
                snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_BT_MIC
                                            : SND_DEVICE_IN_VOIP_COMM_BT_MIC;
        }
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER) ||
               compare_device_type(out_devices, AUDIO_DEVICE_OUT_SPEAKER_SAFE)) {
        snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_SPEAKER_MIC
                                    : SND_DEVICE_IN_VOIP_COMM_SPEAKER_MIC;
    } else if (compare_device_type(out_devices, AUDIO_DEVICE_OUT_EARPIECE)) {
        snd_device = sdev->fmc_mode ? SND_DEVICE_IN_VOIP_FMC_HANDSET_MIC
                                    : SND_DEVICE_IN_VOIP_COMM_HANDSET_MIC;
    }

    return snd_device;
}

snd_device_t sec_platform_get_input_snd_device_by_source(struct audio_device *adev,
                                                         struct stream_in *in __unused,
                                                         struct listnode *in_devices,
                                                         audio_source_t source,
                                                         int channel_count)
{
    if (!adev || !in_devices || list_empty(in_devices))
        return SND_DEVICE_NONE;

    if (source == AUDIO_SOURCE_VOICE_RECOGNITION) {
        if (is_sco_in_device_type(in_devices)) {
            if (adev->bt_wb_speech_enabled)
                return adev->bluetooth_nrec ? SND_DEVICE_IN_VR_BT_MIC_16K
                                            : SND_DEVICE_IN_VR_BT_MIC_NREC_16K;
            return adev->bluetooth_nrec ? SND_DEVICE_IN_VR_BT_MIC
                                        : SND_DEVICE_IN_VR_BT_MIC_NREC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_HEADSET) ||
                   compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_DEVICE)) {
            return SND_DEVICE_IN_VR_USB_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_WIRED_HEADSET)) {
            return SND_DEVICE_IN_VR_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BACK_MIC)) {
            return SND_DEVICE_IN_VR_SUB_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BUILTIN_MIC)) {
            return SND_DEVICE_IN_VR_MAIN_MIC;
        }
        return SND_DEVICE_NONE;
    }

    if (source == AUDIO_SOURCE_CAMCORDER) {
        if (compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_HEADSET) ||
            compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_DEVICE)) {
            return SND_DEVICE_IN_REC_USB_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_WIRED_HEADSET)) {
            return SND_DEVICE_IN_REC_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BUILTIN_MIC) ||
                   compare_device_type(in_devices, AUDIO_DEVICE_IN_BACK_MIC)) {
            if (channel_count >= 2)
                return SND_DEVICE_IN_CAMCORDER_STEREO_MIC;
            if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BACK_MIC))
                return SND_DEVICE_IN_CAMCORDER_SUB_MIC;
            return SND_DEVICE_IN_CAMCORDER_MIC;
        }
        return SND_DEVICE_NONE;
    }

    if (source == AUDIO_SOURCE_DEFAULT || source == AUDIO_SOURCE_MIC ||
        source == AUDIO_SOURCE_UNPROCESSED) {
        if (is_sco_in_device_type(in_devices)) {
            if (adev->bt_wb_speech_enabled)
                return adev->bluetooth_nrec ? SND_DEVICE_IN_REC_BT_MIC_16K
                                            : SND_DEVICE_IN_REC_BT_MIC_NREC_16K;
            return adev->bluetooth_nrec ? SND_DEVICE_IN_REC_BT_MIC
                                        : SND_DEVICE_IN_REC_BT_MIC_NREC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_HEADSET) ||
                   compare_device_type(in_devices, AUDIO_DEVICE_IN_USB_DEVICE)) {
            return SND_DEVICE_IN_REC_USB_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_WIRED_HEADSET)) {
            return SND_DEVICE_IN_REC_HEADSET_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BACK_MIC)) {
            return (channel_count >= 2) ? SND_DEVICE_IN_REC_STEREO_MIC
                                        : SND_DEVICE_IN_REC_SUB_MIC;
        } else if (compare_device_type(in_devices, AUDIO_DEVICE_IN_BUILTIN_MIC)) {
            return (channel_count >= 2) ? SND_DEVICE_IN_REC_STEREO_MIC
                                        : SND_DEVICE_IN_REC_MAIN_MIC;
        }
    }

    return SND_DEVICE_NONE;
}

void sec_handle_voip_mode(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return;

    if (adev->mode == AUDIO_MODE_IN_COMMUNICATION) {
        if (get_usecase_from_list(adev, USECASE_AUDIO_PLAYBACK_FM) != NULL) {
            struct str_parms *parms = str_parms_create_str("handle_fm=0");
            if (parms) {
                ALOGI("%s: FM force stop for voip", __func__);
                audio_extn_fm_set_parameters(adev, parms);
                str_parms_destroy(parms);
            }
        }
    }
}

static bool sec_is_btsco_out_snd_device(snd_device_t snd_device)
{
    switch (snd_device) {
    case SND_DEVICE_OUT_BT_HEADSET:
    case SND_DEVICE_OUT_BT_HEADSET_NREC:
    case SND_DEVICE_OUT_BT_HEADSET_16K:
    case SND_DEVICE_OUT_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_EVS:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_EVS:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_16K_EVS:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K_EVS:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_NREC:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_16K:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_NREC:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_16K:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_NREC_16K:
        return true;
    default:
        return false;
    }
}

static bool sec_is_btsco_in_snd_device(snd_device_t snd_device)
{
    switch (snd_device) {
    case SND_DEVICE_IN_REC_BT_MIC:
    case SND_DEVICE_IN_REC_BT_MIC_NREC:
    case SND_DEVICE_IN_REC_BT_MIC_16K:
    case SND_DEVICE_IN_REC_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_VR_BT_MIC:
    case SND_DEVICE_IN_VR_BT_MIC_NREC:
    case SND_DEVICE_IN_VR_BT_MIC_16K:
    case SND_DEVICE_IN_VR_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC:
    case SND_DEVICE_IN_CALL_BT_MIC_EVS:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC_EVS:
    case SND_DEVICE_IN_CALL_BT_MIC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC_16K_EVS:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC_16K_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K_EVS:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC_NREC:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC_16K:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC_NREC:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC_16K:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC_NREC_16K:
        return true;
    default:
        return false;
    }
}

bool sec_is_btsco_device(snd_device_t out_snd_device, snd_device_t in_snd_device)
{
    return sec_is_btsco_out_snd_device(out_snd_device) ||
           sec_is_btsco_in_snd_device(in_snd_device);
}

bool sec_get_btsco_sample_rate(snd_device_t snd_device, const char **rate_str, bool *is_rx_dev)
{
    if (!rate_str || !is_rx_dev)
        return false;

    if (sec_is_btsco_out_snd_device(snd_device)) {
        *is_rx_dev = true;
    } else if (sec_is_btsco_in_snd_device(snd_device)) {
        *is_rx_dev = false;
    } else {
        return false;
    }

    switch (snd_device) {
    case SND_DEVICE_OUT_BT_HEADSET_16K:
    case SND_DEVICE_OUT_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_16K_EVS:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_CALL_BT_HEADSET_NREC_16K_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_16K_EVS:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_WIFI_CALL_BT_HEADSET_NREC_16K_EVS:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_16K:
    case SND_DEVICE_OUT_VOIP_COMM_BT_HEADSET_NREC_16K:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_16K:
    case SND_DEVICE_OUT_VOIP_FMC_BT_HEADSET_NREC_16K:
    case SND_DEVICE_IN_REC_BT_MIC_16K:
    case SND_DEVICE_IN_REC_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_VR_BT_MIC_16K:
    case SND_DEVICE_IN_VR_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC_16K_EVS:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_CALL_BT_MIC_NREC_16K_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_16K_EVS:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_WIFI_CALL_BT_MIC_NREC_16K_EVS:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC_16K:
    case SND_DEVICE_IN_VOIP_COMM_BT_MIC_NREC_16K:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC_16K:
    case SND_DEVICE_IN_VOIP_FMC_BT_MIC_NREC_16K:
        *rate_str = "KHZ_16";
        break;
    default:
        *rate_str = "KHZ_8";
        break;
    }

    return true;
}

void set_check_a2dp_restore_for_connect(struct audio_device *adev)
{
    struct listnode *node;
    struct audio_usecase *uc;

    if (!adev)
        return;

    list_for_each(node, &adev->usecase_list) {
        uc = node_to_item(node, struct audio_usecase, list);
        if (uc->type == PCM_PLAYBACK && uc->stream.out &&
            !uc->stream.out->standby && is_a2dp_out_device_type(&uc->device_list)) {
            audio_extn_a2dp_set_handoff_mode(true);
            ALOGD("%s: a2dp device needs reroute on reconnect", __func__);
            select_devices(adev, uc->id);
            audio_extn_a2dp_set_handoff_mode(false);
            return;
        }
    }
}

int sec_set_parameters(struct audio_device *adev, struct str_parms *parms)
{
    struct sec_audio_device *sdev;
    char value[64] = {0};
    int val = 0;

    if (!adev || !adev->sec_adev || !parms)
        return 0;

    sdev = adev->sec_adev;

    if (str_parms_get_int(parms, "g_sco_samplerate", &val) >= 0) {
        bool wb = (val == 16000);
        str_parms_del(parms, "g_sco_samplerate");
        if (adev->bt_wb_speech_enabled != wb) {
            ALOGI("%s: BT SCO samplerate changed -> %s", __func__, wb ? "16k" : "8k");
            adev->bt_wb_speech_enabled = wb;
            if (adev->primary_output &&
                is_sco_out_device_type(&adev->primary_output->device_list)) {
                if (voice_is_in_call(adev) && sdev->cur_modem < 2) {
                    select_devices(adev, sdev->modem_usecase[sdev->cur_modem]);
                } else if (list_length(&adev->primary_output->device_list) == 1 &&
                           adev->mode == AUDIO_MODE_RINGTONE &&
                           !adev->primary_output->standby) {
                    struct stream_out *out = adev->primary_output;
                    pthread_mutex_unlock(&adev->lock);
                    out->stream.common.standby(&out->stream.common);
                    pthread_mutex_lock(&adev->lock);
                }
            }
        }
    }

    if (str_parms_get_str(parms, AUDIO_PARAMETER_DEVICE_CONNECT, value, sizeof(value)) >= 0) {
        audio_devices_t dev = (audio_devices_t)atoi(value);
        if (audio_is_a2dp_out_device(dev)) {
            int fmt = 0;
            if (str_parms_get_int(parms, "format", &fmt) >= 0 && (fmt & 0x200000)) {
                if (!sdev->bt_offload) {
                    ALOGD("%s: bt_offload state changed false -> true", __func__);
                    sdev->bt_offload = true;
                }
            }
            set_check_a2dp_restore_for_connect(adev);
        }
    }

    if (str_parms_get_str(parms, AUDIO_PARAMETER_DEVICE_DISCONNECT, value, sizeof(value)) >= 0) {
        audio_devices_t dev = (audio_devices_t)atoi(value);
        if (audio_is_a2dp_out_device(dev)) {
            if (sdev->bt_offload) {
                ALOGD("%s: bt_offload state changed true -> false", __func__);
                sdev->bt_offload = false;
            }
        }
    }

    if (str_parms_get_int(parms, "g_hw_display_rotation", &val) >= 0) {
        sec_update_soundbooster_rotation_info(adev, val);
        if (adev->primary_output)
            sec_set_soundbooster_rotation(adev->primary_output);
    }

    if (str_parms_get_int(parms, "l_hw_flat_motion_state", &val) >= 0) {
        sdev->sb_flatmotion = val;
        sec_set_soundbooster_flatmotion(adev);
    }

    if (str_parms_get_int(parms, "g_effect_offload_vsp_param", &val) >= 0) {
        sdev->offload_vsp_param = val;
        if (sdev->offload_effect_active)
            sec_offload_effect_update(adev, 0x40);
    }

    if (str_parms_get_int(parms, "g_effect_sound_balance_value", &val) >= 0) {
        if (val >= 0 && val <= 100) {
            sdev->offload_lrsm[1] = val - 50;
            if (sdev->offload_effect_active)
                sec_offload_effect_update(adev, 0x80);
        }
    }

    if (str_parms_get_str(parms, "g_effect_to_mono_enable", value, sizeof(value)) >= 0) {
        sdev->offload_lrsm[0] = (strcmp(value, "true") == 0) ? 1 : 0;
        if (sdev->offload_effect_active)
            sec_offload_effect_update(adev, 0x80);
    }

    if (str_parms_get_str(parms, "l_stream_music_active", value, sizeof(value)) >= 0) {
        sdev->stream_music_active = (strcmp(value, "true") == 0);
        sec_offload_effect_update(adev, sdev->stream_music_active ? 0x100000 : 0x200000);
        str_parms_del(parms, "l_stream_music_active");
    }

    if (str_parms_get_str(parms, "g_record_tx_inversion", value, sizeof(value)) >= 0) {
        sdev->record_tx_inversion = (strcmp(value, "true") == 0);
    }

    if (str_parms_get_int(parms, "g_record_beamforming_mode", &val) >= 0) {
        if (val >= 0 && val <= 3)
            sdev->beamforming_mode = val;
        else
            sdev->beamforming_mode = -1;
        ALOGD("%s: beamforming_mode = %d", __func__, sdev->beamforming_mode);
    }

    if (str_parms_get_str(parms, "l_multi_mic_key", value, sizeof(value)) >= 0) {
        if (str_parms_get_int(parms, "mode", &val) >= 0) {
            bool multi = (val == 2);
            if (sdev->multidevice_rec != multi) {
                ALOGI("%s: multidevice_rec changed (%d -> %d)", __func__,
                      sdev->multidevice_rec, multi);
                sdev->multidevice_rec = multi;
            }
            str_parms_del(parms, "mode");
        }
        str_parms_del(parms, "l_multi_mic_key");
    }

    if (str_parms_get_int(parms, "l_mic_input_control_mode", &val) >= 0) {
        if (sdev->mic_input_control_mode != val) {
            sdev->mic_input_control_mode = val;
            ALOGD("%s: voip_isolation_mode = %d", __func__, val);
            sec_set_voip_effect_videocall(adev);
        }
        str_parms_del(parms, "l_mic_input_control_mode");
    }

    if (str_parms_get_int(parms, "l_mic_input_control_mode_2mic", &val) >= 0) {
        if (val >= 0 && val <= 100) {
            int mode = val + 10;
            if (sdev->mic_input_control_mode != mode) {
                ALOGI("%s: mic_input_control_mode(2mic) changed (%d -> %d)", __func__,
                      sdev->mic_input_control_mode, mode);
                sdev->mic_input_control_mode = mode;
                if (voice_extn_compress_voip_is_active(adev))
                    select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
            }
        }
        str_parms_del(parms, "l_mic_input_control_mode_2mic");
    }

    if (str_parms_get_int(parms, "l_call_nc_booster_enable", &val) >= 0) {
        if (sdev->nc_booster_mode != val) {
            sdev->nc_booster_mode = val;
            ALOGI("%s: nc_booster_mode = %d", __func__, val);
            if (voice_is_in_call(adev) && sdev->cur_modem < 2) {
                select_devices(adev, sdev->modem_usecase[sdev->cur_modem]);
                voice_set_volume(adev, adev->voice.volume);
            } else if (voice_extn_compress_voip_is_active(adev)) {
                select_devices(adev, USECASE_COMPRESS_VOIP_CALL);
            }
        }
        str_parms_del(parms, "l_call_nc_booster_enable");
    }

    if (str_parms_get_str(parms, "g_call_forwarding_enable", value, sizeof(value)) >= 0) {
        bool enable = (strcmp(value, "true") == 0);
        if (sdev->call_forwarding != enable) {
            sdev->call_forwarding = enable;
            sec_set_call_forwarding(adev, enable);
        }
    }

    return 0;
}

void sec_set_sb_parameter(struct audio_device *adev, int mode, bool force)
{
    struct sec_audio_device *sdev;

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;
    if (!force && sdev->sb_mode == mode)
        return;

    if (mode != 0 && sdev->sb_mode != 0)
        sec_set_mixer_value_int(adev, "SB enable", 0);

    sec_set_mixer_value_int(adev, "SB enable", mode);
    sdev->sb_mode = mode;
    ALOGD("%s: SB enable force:%d set %d", __func__, force, mode);
}

void sec_update_soundbooster_rotation_info(struct audio_device *adev, int rotation)
{
    int mapped;

    if (!adev || !adev->sec_adev)
        return;

    if (rotation == 3)
        mapped = 1;
    else if (rotation == 1)
        mapped = 3;
    else
        mapped = rotation;

    adev->sec_adev->sb_rotation[1] = mapped;
    ALOGD("%s: %d", __func__, mapped);
}

void sec_set_soundbooster_rotation(struct stream_out *out)
{
    struct audio_device *adev;
    struct sec_audio_device *sdev;
    struct mixer_ctl *ctl;
    bool spk_active = false;
    int slot;

    if (!out || !out->dev || !out->dev->sec_adev)
        return;

    adev = out->dev;
    sdev = adev->sec_adev;

    if (out->usecase == USECASE_AUDIO_PLAYBACK_DEEP_BUFFER ||
        out->usecase == USECASE_AUDIO_PLAYBACK_LOW_LATENCY ||
        out->usecase == USECASE_AUDIO_PLAYBACK_OFFLOAD) {
        spk_active = compare_device_type(&out->device_list, AUDIO_DEVICE_OUT_SPEAKER);
    }

    if (!spk_active && out->usecase == USECASE_AUDIO_PLAYBACK_PRIMARY &&
        !sdev->upper_spk_amp_muted) {
        spk_active = (get_device_types(&out->device_list) & AUDIO_DEVICE_OUT_SPEAKER) != 0;
    }

    if (!spk_active)
        return;

    switch (out->usecase) {
    case USECASE_AUDIO_PLAYBACK_DEEP_BUFFER:
    case USECASE_AUDIO_PLAYBACK_OFFLOAD:
        slot = 0;
        break;
    case USECASE_AUDIO_PLAYBACK_LOW_LATENCY:
        slot = 1;
        break;
    case USECASE_AUDIO_PLAYBACK_PRIMARY:
        slot = 2;
        break;
    default:
        slot = sdev->sb_rotation[0];
        break;
    }

    sdev->sb_rotation[0] = slot;
    ALOGD("%s: SB rotation set %d, %d", __func__, sdev->sb_rotation[0], sdev->sb_rotation[1]);

    ctl = mixer_get_ctl_by_name(adev->mixer, "SB rotation");
    if (ctl)
        mixer_ctl_set_array(ctl, sdev->sb_rotation, 2);
}

void sec_set_soundbooster_volume(struct stream_out *out)
{
    int sb_vol;

    if (!out || !out->dev)
        return;

    if (out->usecase != USECASE_AUDIO_PLAYBACK_DEEP_BUFFER ||
        !compare_device_type(&out->device_list, AUDIO_DEVICE_OUT_SPEAKER))
        return;

    sb_vol = (int)(out->volume_l * 15.0f * 540.0f);
    ALOGD("%s: SB RX Volume set %d", __func__, sb_vol);
    sec_set_mixer_value_int(out->dev, "SB RX Volume", sb_vol);
}

void sec_set_soundbooster_flatmotion(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return;

    ALOGD("%s: SB flatmotion set %d", __func__, adev->sec_adev->sb_flatmotion);
    sec_set_mixer_value_int(adev, "SB flatmotion", adev->sec_adev->sb_flatmotion);
}

void sec_set_fm_soundbooster_vol(struct audio_device *adev, float vol)
{
    int sb_vol;

    if (!adev)
        return;

    sb_vol = (int)(vol * 15.0f * 540.0f);
    ALOGD("%s: SB FM RX Volume set %d", __func__, sb_vol);
    sec_set_mixer_value_int(adev, "SB FM RX Volume", sb_vol);
}

void sec_offload_effect_update(struct audio_device *adev, unsigned int mask)
{
    struct sec_audio_device *sdev;
    struct mixer_ctl *ctl;

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;

    if (mask & 0x40) {
        ctl = mixer_get_ctl_by_name(adev->mixer, "VSP data");
        if (ctl) {
            mixer_ctl_set_value(ctl, 0, sdev->offload_vsp_param);
            ALOGD("%s: VSP,%d", __func__, sdev->offload_vsp_param);
        }
    } else if (mask & 0x4000) {
        sdev->offload_vsp_param = SEC_OFFLOAD_VSP_DEFAULT;
    }

    if (mask & 0x80) {
        ctl = mixer_get_ctl_by_name(adev->mixer, "LRSM data");
        if (ctl) {
            mixer_ctl_set_array(ctl, sdev->offload_lrsm, 2);
            ALOGD("%s: Sound Balance,%d,%d", __func__,
                  sdev->offload_lrsm[0], sdev->offload_lrsm[1]);
        }
    }

    if (sdev->effect_update_by_hal) {
        if (mask & 0x14003f)
            sdev->effect_update_by_hal(adev->mixer, mask & 0x14003f);
        else if (mask & 0x283f00)
            sdev->effect_update_by_hal(adev->mixer, mask & 0x283f00);
    }
}

void sec_offload_effect_start(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return;

    adev->sec_adev->offload_effect_active = true;
    sec_offload_effect_update(adev, 0x1500ff);
}

void sec_offload_effect_stop(struct audio_device *adev)
{
    struct sec_audio_device *sdev;

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;
    if (!sdev->offload_effect_active)
        return;

    sdev->offload_effect_active = false;
    if (sdev->effect_update_by_hal)
        sdev->effect_update_by_hal(NULL, 0);
}

void sec_offload_effect_reset(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return;

    adev->sec_adev->offload_effect_active = false;
    adev->sec_adev->offload_vsp_param = SEC_OFFLOAD_VSP_DEFAULT;
}

bool sec_is_in_call_rec_source(audio_source_t source)
{
    return source == AUDIO_SOURCE_VOICE_UPLINK ||
           source == AUDIO_SOURCE_VOICE_DOWNLINK ||
           source == AUDIO_SOURCE_VOICE_CALL;
}

bool sec_is_in_call_rec_stream(const struct stream_in *in)
{
    if (!in)
        return false;

    return sec_is_in_call_rec_source((audio_source_t)in->source);
}

bool sec_is_fast_capture(const struct stream_in *in)
{
    if (!in)
        return false;

    return in->sample_rate == 48000 && (in->flags & AUDIO_INPUT_FLAG_FAST) != 0;
}

int sec_route_input_stream(struct stream_in *in, audio_source_t new_source)
{
    if (!in || !in->sec_in)
        return 0;

    if ((audio_source_t)in->source != new_source &&
        sec_is_in_call_rec_source(new_source) &&
        !in->standby) {
        ALOGI("%s: pcm_reconfig = true to update call_rec", __func__);
        in->sec_in->pcm_reconfig = true;
    }

    return 0;
}

void sec_voice_set_dha_data(struct audio_device *adev, const char *param_str, int action)
{
    struct sec_audio_device *sdev;
    struct mixer_ctl *ctl;
    int reset_data[14] = {0};

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;
    if (action != 2 && !sdev->dha_call_param_enabled)
        return;

    if (action == 2) {
        char buf[64] = {0};
        char *saveptr = NULL;
        char *tok;
        int idx = 0;

        memset(sdev->dha_data, 0, sizeof(sdev->dha_data));
        if (param_str) {
            strlcpy(buf, param_str, sizeof(buf));
            tok = strtok_r(buf, ",", &saveptr);
            while (tok && idx < 14) {
                sdev->dha_data[idx++] = atoi(tok);
                tok = strtok_r(NULL, ",", &saveptr);
            }
            if (sdev->dha_data[0] == 0)
                memset(sdev->dha_data, 0, sizeof(sdev->dha_data));
        }
    }

    if (action == 0) {
        ctl = mixer_get_ctl_by_name(adev->mixer, "Sec Set DHA data");
        if (!ctl) {
            ALOGE("%s: Could not get ctl for Sec Set DHA data", __func__);
            return;
        }
        ALOGD("%s: reset DHA data", __func__);
        mixer_ctl_set_array(ctl, reset_data, 14);
        return;
    }

    if (adev->mode != AUDIO_MODE_IN_CALL &&
        !(adev->mode == AUDIO_MODE_IN_COMMUNICATION && (sdev->voip_wifi || sdev->csvt_mode))) {
        ALOGV("%s: skip DHA update outside call/VoWiFi/CSVT mode", __func__);
        return;
    }

    ctl = mixer_get_ctl_by_name(adev->mixer, "Sec Set DHA data");
    if (!ctl) {
        ALOGE("%s: Could not get ctl for Sec Set DHA data", __func__);
        return;
    }

    ALOGD("%s: set DHA mode:%d select:%d", __func__, sdev->dha_data[0], sdev->dha_data[1]);
    mixer_ctl_set_array(ctl, sdev->dha_data, 14);
}

int sec_platform_set_speaker_sensor(struct audio_device *adev, int state)
{
    if (!adev)
        return -EINVAL;

    ALOGV("%s: state = %d", __func__, state);
    return sec_set_mixer_value_int(adev, "Speaker Sensor Mode", state);
}

void sec_set_dsp_aec_effect(struct audio_device *adev, struct stream_in *in)
{
    int enable = 1;

    if (!adev)
        return;

    if (in && in->source != AUDIO_SOURCE_MIC && adev->mode != AUDIO_MODE_IN_CALL)
        enable = in->enable_aec ? 1 : 0;

    sec_set_mixer_value_int(adev, "DSP AEC Effect", enable);
}

int sec_set_voip_effect_videocall(struct audio_device *adev)
{
    struct sec_audio_device *sdev;
    struct audio_usecase *uc;
    int effect_type;

    if (!adev || !adev->sec_adev)
        return 0;

    sdev = adev->sec_adev;
    effect_type = sdev->mic_input_control_mode;
    if (effect_type < 0 || effect_type >= 10)
        return 0;

    uc = get_usecase_from_list(adev, USECASE_COMPRESS_VOIP_CALL);
    if (!uc || !uc->stream.out)
        return 0;

    if (!compare_device_type(&uc->stream.out->device_list, AUDIO_DEVICE_OUT_SPEAKER))
        effect_type = 0;

    ALOGD("%s: effect_type = %d", __func__, effect_type);
    return sec_set_mixer_value_int(adev, "Voice Isolation Mode", effect_type);
}

bool sec_is_call_forwarding(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return false;

    return adev->sec_adev->call_forwarding;
}

void sec_set_call_forwarding(struct audio_device *adev, bool enable)
{
    struct sec_audio_device *sdev;
    struct listnode *node;
    struct audio_usecase *uc;
    char mixer_ctl[128] = {0};
    const char *incall_music_name;

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;
    ALOGI("%s: set (%d)", __func__, enable);

    if (enable && !voice_is_call_state_active(adev)) {
        ALOGW("%s: call is not active, skip enabling", __func__);
        return;
    }

    if (!adev->primary_output || !adev->primary_output->sec_out) {
        ALOGW("%s: primary output is null", __func__);
        return;
    }

    adev->primary_output->sec_out->pcm_reconfig = true;
    incall_music_name = (sdev->cur_modem == 1) ? "Incall_Music_2" : "Incall_Music";
    snprintf(mixer_ctl, sizeof(mixer_ctl), "%s Audio Mixer MultiMedia11", incall_music_name);

    if (!enable) {
        adev->primary_output->config = pcm_config_primary;
        sec_set_mixer_value_int(adev, "MultiMedia1 Mixer VOC_REC_DL", 0);
        sec_set_mixer_value_int(adev, mixer_ctl, 0);
        list_for_each(node, &adev->usecase_list) {
            uc = node_to_item(node, struct audio_usecase, list);
            select_devices(adev, uc->id);
        }
        return;
    }

    adev->primary_output->config = pcm_config_call_fwd;
    list_for_each(node, &adev->usecase_list) {
        uc = node_to_item(node, struct audio_usecase, list);
        select_devices(adev, uc->id);
    }
    sec_set_mixer_value_int(adev, "MultiMedia1 Mixer VOC_REC_DL", 1);
    sec_set_mixer_value_int(adev, mixer_ctl, 1);
}

/*
 * Convert between Android AUDIO_FORMAT_PCM_8_24_BIT (Q8.24, LSB-aligned in
 * 32-bit word) and Q6ASM S24_LE / S32_LE (Q24.8, MSB-aligned in bits [31:8]).
 * dir == 0: playback (Q8.24 -> Q24.8, shift left by 8)
 * dir != 0: capture  (Q24.8 -> Q8.24, arithmetic shift right by 8)
 */
void sec_convert_8_24_format(int dir, void *buf, size_t bytes)
{
    if (!buf || bytes < sizeof(int32_t)) {
        ALOGW("%s: invalid buffer or size (%zu)", __func__, bytes);
        return;
    }

    size_t samples = bytes / sizeof(int32_t);
    if (dir) {
        int32_t *p = (int32_t *)buf;
        for (size_t i = 0; i < samples; i++)
            p[i] >>= 8;
    } else {
        uint32_t *p = (uint32_t *)buf;
        for (size_t i = 0; i < samples; i++)
            p[i] <<= 8;
    }
}
