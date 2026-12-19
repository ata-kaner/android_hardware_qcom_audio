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
struct pcm_config;
struct mixer;

#ifdef SEC_AUDIO_ENABLED

struct sec_audio_device {
    bool dual_spk_left_power_enabled;
    bool upper_spk_amp_muted;
    bool spk_amp_muted;
    bool dsm_tx_enabled;
    struct pcm *dsm_tx_pcm;

    /* Voice / IMS / Dual-SIM state */
    unsigned int cur_modem;
    audio_usecase_t modem_usecase[2];
    int vsid_map[2];
    int tty_mode_sim[2];
    int call_band; /* 0: NB, 1: WB, 2: SWB/EVS */
    bool voip_wifi;
    bool csvt_mode;
    bool fmc_mode;
    bool real_call;
    bool extra_volume;
    bool voip_extra_volume;
    bool all_sound_mute;
    bool nb_quality;
    bool ringbacktone;
    int voice_device_info;
    bool bt_offload;

    /* UHQ / Upscaler state */
    unsigned int ext_samplerate;
    int upscaler_mode;
    bool need_update_upscaler;

    /* SoundBooster DSP state */
    int sb_mode;
    int sb_rotation[2]; /* [0]: stream_slot, [1]: rotation */
    int sb_flatmotion;

    /* Offload effect VSP / LRSM state */
    void *offload_effect_lib;
    void (*effect_update_by_hal)(struct mixer *mixer, unsigned int mask);
    bool offload_effect_active;
    bool stream_music_active;
    int offload_vsp_param;
    int offload_lrsm[2]; /* [0]: to_mono, [1]: balance - 50 */

    /* Recording state */
    bool record_tx_inversion;
    int beamforming_mode;
    bool multidevice_rec;

    /* DHA / VoIP effect state */
    bool dha_call_param_enabled;
    int dha_data[14];
    int mic_input_control_mode;
    int nc_booster_mode;
    bool call_forwarding;
};

struct sec_stream_out {
    bool initialized;
    bool pcm_reconfig;
    bool wide_res_enabled;
    int uhq_flag;
};

struct sec_stream_in {
    bool pcm_reconfig;
};

extern struct pcm_config pcm_config_primary;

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

int sec_set_mixer_value_int(struct audio_device *adev, const char *ctl_name, int val);
int sec_voice_set_device_info(struct audio_device *adev, struct listnode *device_list);
void sec_voice_reset_device_info(struct audio_device *adev);
int sec_voice_set_rx_mute(struct audio_device *adev, bool mute);
int sec_platform_set_nb_quality(struct audio_device *adev, bool enable);
int sec_voice_set_parameters(struct audio_device *adev, struct str_parms *parms);
void sec_get_parameters(struct audio_device *adev, struct str_parms *query,
                        struct str_parms *reply);
bool sec_add_specific_backend_name(struct audio_device *adev, char *mixer_path,
                                   size_t max_len, snd_device_t snd_device, int uc_type);

snd_device_t sec_platform_get_output_snd_device_for_call(struct audio_device *adev,
                                                         struct listnode *devices);
snd_device_t sec_platform_get_output_snd_device_for_voip(struct audio_device *adev,
                                                         struct listnode *devices);
snd_device_t sec_platform_get_input_snd_device_for_call(struct audio_device *adev,
                                                        struct listnode *out_devices);
snd_device_t sec_platform_get_input_snd_device_for_voip(struct audio_device *adev,
                                                        struct listnode *out_devices);
snd_device_t sec_platform_get_input_snd_device_by_source(struct audio_device *adev,
                                                         struct stream_in *in,
                                                         struct listnode *in_devices,
                                                         audio_source_t source,
                                                         int channel_count);
void sec_handle_voip_mode(struct audio_device *adev);

bool sec_is_btsco_device(snd_device_t out_snd_device, snd_device_t in_snd_device);
bool sec_get_btsco_sample_rate(snd_device_t snd_device, const char **rate_str, bool *is_rx_dev);
void set_check_a2dp_restore_for_connect(struct audio_device *adev);
int sec_set_parameters(struct audio_device *adev, struct str_parms *parms);

void sec_set_need_update_upscaler(struct audio_device *adev, bool update);
bool sec_get_need_update_upscaler(struct audio_device *adev);
void sec_handle_uhq_configuration(struct stream_out *out, int format);
void sec_update_uhq_output_stream(struct stream_out *out, int uhq_flag);
void sec_check_and_set_uhq_output_cfg(struct stream_out *out, int uhq_flag);
void sec_apply_upscaler_mixer(struct audio_device *adev, bool is_offload);

void sec_set_sb_parameter(struct audio_device *adev, int mode, bool force);
void sec_update_soundbooster_rotation_info(struct audio_device *adev, int rotation);
void sec_set_soundbooster_rotation(struct stream_out *out);
void sec_set_soundbooster_volume(struct stream_out *out);
void sec_set_soundbooster_flatmotion(struct audio_device *adev);
void sec_set_fm_soundbooster_vol(struct audio_device *adev, float vol);

void sec_offload_effect_update(struct audio_device *adev, unsigned int mask);
void sec_offload_effect_start(struct audio_device *adev);
void sec_offload_effect_stop(struct audio_device *adev);
void sec_offload_effect_reset(struct audio_device *adev);

bool sec_is_in_call_rec_source(audio_source_t source);
bool sec_is_in_call_rec_stream(const struct stream_in *in);
bool sec_is_fast_capture(const struct stream_in *in);
int sec_route_input_stream(struct stream_in *in, audio_source_t new_source);

void sec_voice_set_dha_data(struct audio_device *adev, const char *param_str, int action);
int sec_platform_set_speaker_sensor(struct audio_device *adev, int state);
void sec_set_dsp_aec_effect(struct audio_device *adev, struct stream_in *in);
int sec_set_voip_effect_videocall(struct audio_device *adev);

bool sec_is_call_forwarding(struct audio_device *adev);
void sec_set_call_forwarding(struct audio_device *adev, bool enable);
void sec_convert_8_24_format(int dir, void *buf, size_t bytes);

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
static inline int sec_voice_set_device_info(struct audio_device *adev __unused,
                                            struct listnode *device_list __unused) { return 0; }
static inline void sec_voice_reset_device_info(struct audio_device *adev __unused) {}
static inline int sec_voice_set_rx_mute(struct audio_device *adev __unused,
                                        bool mute __unused) { return 0; }
static inline int sec_platform_set_nb_quality(struct audio_device *adev __unused,
                                              bool enable __unused) { return 0; }
static inline int sec_voice_set_parameters(struct audio_device *adev __unused,
                                           struct str_parms *parms __unused) { return 0; }
static inline void sec_get_parameters(struct audio_device *adev __unused,
                                      struct str_parms *query __unused,
                                      struct str_parms *reply __unused) {}
static inline bool sec_add_specific_backend_name(struct audio_device *adev __unused,
                                                 char *mixer_path __unused,
                                                 size_t max_len __unused,
                                                 snd_device_t snd_device __unused,
                                                 int uc_type __unused) { return false; }
static inline snd_device_t sec_platform_get_output_snd_device_for_call(
        struct audio_device *adev __unused, struct listnode *devices __unused)
{
    return 0;
}
static inline snd_device_t sec_platform_get_output_snd_device_for_voip(
        struct audio_device *adev __unused, struct listnode *devices __unused)
{
    return 0;
}
static inline snd_device_t sec_platform_get_input_snd_device_for_call(
        struct audio_device *adev __unused, struct listnode *out_devices __unused)
{
    return 0;
}
static inline snd_device_t sec_platform_get_input_snd_device_for_voip(
        struct audio_device *adev __unused, struct listnode *out_devices __unused)
{
    return 0;
}
static inline snd_device_t sec_platform_get_input_snd_device_by_source(
        struct audio_device *adev __unused, struct stream_in *in __unused,
        struct listnode *in_devices __unused, audio_source_t source __unused,
        int channel_count __unused)
{
    return 0;
}
static inline void sec_handle_voip_mode(struct audio_device *adev __unused) {}
static inline bool sec_is_btsco_device(snd_device_t out_snd_device __unused,
                                       snd_device_t in_snd_device __unused) { return false; }
static inline bool sec_get_btsco_sample_rate(snd_device_t snd_device __unused,
                                             const char **rate_str __unused,
                                             bool *is_rx_dev __unused) { return false; }
static inline void set_check_a2dp_restore_for_connect(struct audio_device *adev __unused) {}
static inline int sec_set_parameters(struct audio_device *adev __unused,
                                     struct str_parms *parms __unused) { return 0; }
static inline void sec_set_need_update_upscaler(struct audio_device *adev __unused,
                                                bool update __unused) {}
static inline bool sec_get_need_update_upscaler(struct audio_device *adev __unused)
{
    return false;
}
static inline void sec_apply_upscaler_mixer(struct audio_device *adev __unused,
                                            bool is_offload __unused) {}
static inline void sec_set_sb_parameter(struct audio_device *adev __unused,
                                        int mode __unused, bool force __unused) {}
static inline void sec_update_soundbooster_rotation_info(struct audio_device *adev __unused,
                                                         int rotation __unused) {}
static inline void sec_set_soundbooster_rotation(struct stream_out *out __unused) {}
static inline void sec_set_soundbooster_volume(struct stream_out *out __unused) {}
static inline void sec_set_soundbooster_flatmotion(struct audio_device *adev __unused) {}
static inline void sec_set_fm_soundbooster_vol(struct audio_device *adev __unused,
                                               float vol __unused) {}
static inline void sec_offload_effect_update(struct audio_device *adev __unused,
                                             unsigned int mask __unused) {}
static inline void sec_offload_effect_start(struct audio_device *adev __unused) {}
static inline void sec_offload_effect_stop(struct audio_device *adev __unused) {}
static inline void sec_offload_effect_reset(struct audio_device *adev __unused) {}
static inline bool sec_is_in_call_rec_source(audio_source_t source __unused) { return false; }
static inline bool sec_is_in_call_rec_stream(const struct stream_in *in __unused) { return false; }
static inline bool sec_is_fast_capture(const struct stream_in *in __unused) { return false; }
static inline int sec_route_input_stream(struct stream_in *in __unused,
                                         audio_source_t new_source __unused) { return 0; }
static inline void sec_voice_set_dha_data(struct audio_device *adev __unused,
                                          const char *param_str __unused,
                                          int action __unused) {}
static inline int sec_platform_set_speaker_sensor(struct audio_device *adev __unused,
                                                  int state __unused) { return 0; }
static inline void sec_set_dsp_aec_effect(struct audio_device *adev __unused,
                                          struct stream_in *in __unused) {}
static inline int sec_set_voip_effect_videocall(struct audio_device *adev __unused)
{
    return 0;
}
static inline bool sec_is_call_forwarding(struct audio_device *adev __unused) { return false; }
static inline void sec_set_call_forwarding(struct audio_device *adev __unused,
                                           bool enable __unused) {}
static inline void sec_convert_8_24_format(int dir __unused,
                                           void *buf __unused,
                                           size_t bytes __unused) {}

#endif /* SEC_AUDIO_ENABLED */

#endif /* SEC_AUDIO_H */
