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
#include <stdlib.h>
#include <log/log.h>

#include "audio_hw.h"
#include "sec_audio.h"

static struct audio_device *g_sec_adev_inst = NULL;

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
