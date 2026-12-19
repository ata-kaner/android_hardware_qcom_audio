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

#define LOG_TAG "audio_hw_sec_dsm"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <log/log.h>

#include "audio_hw.h"
#include "platform.h"
#include "platform_api.h"
#include "sec_audio.h"

static struct pcm_config pcm_config_dsm_tx = {
    .channels = 2,
    .rate = 48000,
    .period_size = 256,
    .period_count = 4,
    .format = PCM_FORMAT_S16_LE,
    .start_threshold = 0,
    .stop_threshold = 0,
    .silence_threshold = 0,
    .silence_size = 0,
    .avail_min = 0,
};

bool sec_is_vi_feedback_snd_device(snd_device_t snd_device)
{
    const char *dev_name;

    if (snd_device < SND_DEVICE_OUT_BEGIN || snd_device >= SND_DEVICE_OUT_END)
        return false;

    dev_name = platform_get_snd_device_name(snd_device);
    if (!dev_name)
        return false;

    return strstr(dev_name, "speaker") != NULL;
}

bool sec_dsm_spkr_prot_is_supported(struct audio_device *adev)
{
    if (!adev || !adev->sec_adev)
        return false;

    if (sec_is_call_forwarding(adev))
        return false;

    return true;
}

void sec_dsm_spkr_prot_control_tx_topology(bool enable, struct audio_device *adev)
{
    struct sec_audio_device *sdev;
    struct audio_usecase *uc_info = NULL;
    int pcm_dev_id;

    if (!adev || !adev->sec_adev)
        return;

    sdev = adev->sec_adev;
    ALOGV("%s: enable:%d, dsm_tx_enabled:%d", __func__, enable, sdev->dsm_tx_enabled);

    if (enable) {
        if (sdev->dsm_tx_enabled)
            return;

        if (sdev->dsm_tx_pcm) {
            pcm_close(sdev->dsm_tx_pcm);
            sdev->dsm_tx_pcm = NULL;
        }

        uc_info = (struct audio_usecase *)calloc(1, sizeof(struct audio_usecase));
        if (!uc_info) {
            ALOGE("%s: failed to allocate audio_usecase", __func__);
            return;
        }

        uc_info->id = USECASE_AUDIO_SPKR_VI_FEEDBACK;
        uc_info->type = PCM_CAPTURE;
        uc_info->in_snd_device = SND_DEVICE_IN_CAPTURE_VI_FEEDBACK;
        uc_info->out_snd_device = SND_DEVICE_NONE;
        list_init(&uc_info->device_list);
        list_add_tail(&adev->usecase_list, &uc_info->list);

        enable_snd_device(adev, SND_DEVICE_IN_CAPTURE_VI_FEEDBACK);
        enable_audio_route(adev, uc_info);

        pcm_dev_id = platform_get_pcm_device_id(uc_info->id, PCM_CAPTURE);
        if (pcm_dev_id < 0) {
            ALOGE("%s: invalid pcm device for usecase (%d)", __func__, uc_info->id);
            goto err_disable;
        }

        sdev->dsm_tx_pcm = pcm_open(adev->snd_card, pcm_dev_id, PCM_IN, &pcm_config_dsm_tx);
        if (!sdev->dsm_tx_pcm) {
            ALOGE("%s: unable to open pcm device (null)", __func__);
            goto err_disable;
        }

        if (!pcm_is_ready(sdev->dsm_tx_pcm)) {
            ALOGE("%s: unable to open pcm device (%s)", __func__,
                  pcm_get_error(sdev->dsm_tx_pcm));
            goto err_disable;
        }

        if (pcm_start(sdev->dsm_tx_pcm) < 0) {
            ALOGE("%s: unable to start pcm device (%s)", __func__,
                  pcm_get_error(sdev->dsm_tx_pcm));
            goto err_disable;
        }

        ALOGD("%s: dsm enabled (c:%d d:%d m:%d)", __func__,
              adev->snd_card, pcm_dev_id, adev->mode);
        sdev->dsm_tx_enabled = true;
        return;
    } else {
        if (!sdev->dsm_tx_enabled)
            return;
    }

err_disable:
    if (sdev->dsm_tx_pcm) {
        pcm_close(sdev->dsm_tx_pcm);
        sdev->dsm_tx_pcm = NULL;
    }

    if (!uc_info)
        uc_info = get_usecase_from_list(adev, USECASE_AUDIO_SPKR_VI_FEEDBACK);

    disable_snd_device(adev, SND_DEVICE_IN_CAPTURE_VI_FEEDBACK);
    if (uc_info) {
        list_remove(&uc_info->list);
        disable_audio_route(adev, uc_info);
        free(uc_info);
    }

    ALOGD("%s: dsm disabled", __func__);
    sdev->dsm_tx_enabled = false;
}

void sec_dsm_spkr_prot_feedback_enable(struct audio_device *adev,
                                       snd_device_t snd_device, bool enable)
{
    struct listnode *node;
    struct audio_usecase *uc;
    bool spk_still_active = false;

    if (!adev || !adev->sec_adev)
        return;

    if (snd_device < SND_DEVICE_OUT_BEGIN || snd_device >= SND_DEVICE_OUT_END)
        return;

    if (enable && !sec_dsm_spkr_prot_is_supported(adev))
        return;

    if (enable) {
        if (sec_is_vi_feedback_snd_device(snd_device))
            sec_dsm_spkr_prot_control_tx_topology(true, adev);
        return;
    }

    if (!adev->sec_adev->dsm_tx_enabled)
        return;

    list_for_each(node, &adev->usecase_list) {
        uc = node_to_item(node, struct audio_usecase, list);
        if (uc->type == PCM_CAPTURE)
            continue;
        if (uc->out_snd_device != snd_device &&
            sec_is_vi_feedback_snd_device(uc->out_snd_device) &&
            adev->snd_dev_ref_cnt[uc->out_snd_device] > 0) {
            spk_still_active = true;
            break;
        }
    }

    if (!spk_still_active && sec_is_vi_feedback_snd_device(snd_device)) {
        ALOGD("%s: spk is not enabled, turn off vi-feedback", __func__);
        sec_dsm_spkr_prot_control_tx_topology(false, adev);
    }
}
