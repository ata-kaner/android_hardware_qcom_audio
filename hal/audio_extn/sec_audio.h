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

#ifndef SEC_AUDIO_H
#define SEC_AUDIO_H

#include <stdbool.h>
#include <stdint.h>
#include <cutils/str_parms.h>
#include <system/audio.h>
#include "platform_api.h"

struct audio_device;
struct stream_out;
struct stream_in;
struct audio_usecase;
struct pcm;

#ifdef SEC_AUDIO_ENABLED

struct sec_audio_device {
    bool dual_spk_left_power_enabled;
    bool upper_spk_amp_muted;
    bool spk_amp_muted;
    bool dsm_tx_enabled;
    struct pcm *dsm_tx_pcm;
};

struct sec_stream_out {
    bool initialized;
};

struct sec_stream_in {
    bool pcm_reconfig;
};

int sec_adev_open(struct audio_device *adev);
void sec_adev_close(struct audio_device *adev);
int sec_open_output_stream(struct stream_out *out);
void sec_close_output_stream(struct stream_out *out);
int sec_open_input_stream(struct stream_in *in);
void sec_close_input_stream(struct stream_in *in);
struct audio_device *sec_get_audio_device_instance(void);

void sec_process_fm_pcm_id(const char **attr);
int sec_platform_set_snd_device_fm_pcm_id(snd_device_t snd_device, int type, int pcm_id);
int sec_platform_get_fm_pcm_device_id(struct audio_device *adev, snd_device_t snd_device, int type);

void sec_add_path_name_by_device(struct audio_device *adev, char *device_name, size_t max_len);
void sec_set_speaker_amp_control(struct audio_device *adev);
void sec_set_speaker_mute_control(struct audio_device *adev, const char *device_name,
                                  int uc_type, bool mute);
void sec_out_set_parameters(struct stream_out *out, struct str_parms *parms);

bool sec_is_vi_feedback_snd_device(snd_device_t snd_device);
bool sec_dsm_spkr_prot_is_supported(struct audio_device *adev);
void sec_dsm_spkr_prot_control_tx_topology(bool enable, struct audio_device *adev);
void sec_dsm_spkr_prot_feedback_enable(struct audio_device *adev,
                                       snd_device_t snd_device, bool enable);

#else

static inline int sec_adev_open(struct audio_device *adev __unused) { return 0; }
static inline void sec_adev_close(struct audio_device *adev __unused) {}
static inline int sec_open_output_stream(struct stream_out *out __unused) { return 0; }
static inline void sec_close_output_stream(struct stream_out *out __unused) {}
static inline int sec_open_input_stream(struct stream_in *in __unused) { return 0; }
static inline void sec_close_input_stream(struct stream_in *in __unused) {}
static inline int sec_platform_get_fm_pcm_device_id(struct audio_device *adev __unused,
                                                    snd_device_t snd_device __unused,
                                                    int type __unused)
{
    return -1;
}
static inline void sec_add_path_name_by_device(struct audio_device *adev __unused,
                                               char *device_name __unused,
                                               size_t max_len __unused) {}
static inline void sec_set_speaker_amp_control(struct audio_device *adev __unused) {}
static inline void sec_set_speaker_mute_control(struct audio_device *adev __unused,
                                                const char *device_name __unused,
                                                int uc_type __unused,
                                                bool mute __unused) {}
static inline void sec_out_set_parameters(struct stream_out *out __unused,
                                          struct str_parms *parms __unused) {}
static inline void sec_dsm_spkr_prot_feedback_enable(struct audio_device *adev __unused,
                                                     snd_device_t snd_device __unused,
                                                     bool enable __unused) {}

#endif /* SEC_AUDIO_ENABLED */

#endif /* SEC_AUDIO_H */
