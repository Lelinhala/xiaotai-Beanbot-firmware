// SPDX-License-Identifier: MIT
#include "stream_internal.h"

#include <stdio.h>
#include <string.h>

#include "xiaotai/json.h"
#include "xiaotai/platform.h"

static xiaotai_stream_control_hooks_t s_controls;

const xiaotai_stream_control_hooks_t *stream_control_hooks(void) { return &s_controls; }

xiaotai_err_t xiaotai_stream_set_control_hooks(const xiaotai_stream_control_hooks_t *hooks)
{
    s_controls = hooks ? *hooks : (xiaotai_stream_control_hooks_t){0};
    return XIAOTAI_OK;
}

void stream_control_hooks_reset(void) { s_controls = (xiaotai_stream_control_hooks_t){0}; }

static int overflow(void)
{
    stream_profile_overflow();
    return -1;
}

static void append_controls(char *out, size_t capacity, size_t *length)
{
    const xiaotai_stream_control_hooks_t *hooks = stream_control_hooks();
    if (!hooks->profile || *length + 2U > capacity) return;
    const size_t room = capacity - *length - 2U; /* comma and closing brace */
    if (!room) {
        stream_profile_overflow();
        return;
    }
    const int n = hooks->profile(out + *length + 1U, room, hooks->ctx);
    if (n > 0 && (size_t)n <= room) {
        out[(*length)++] = ',';
        *length += (size_t)n;
    } else if (n < 0) {
        stream_profile_overflow();
    }
}

static int write_profile(char *out, size_t capacity, void *ctx)
{
    (void)ctx;
    if (!out || !capacity) return overflow();
    const xiaotai_stream_config_t *config = stream_config();
    /* Compose in bounded local storage so the platform may give an
     * exact-sized output (the scene does not include a terminator). */
    char audio[192];
    const xiaotai_link_media_t *media = stream_audio();
    xiaotai_json_writer_t json;
    xiaotai_json_writer_init(&json, audio, sizeof(audio));
    xiaotai_json_object_begin(&json, NULL);
    if (media->send) {
        xiaotai_json_put_int(&json, "up_audio_streamid", media->send_stream);
        xiaotai_json_array_begin(&json, "up_audio_mt");
        xiaotai_json_put_string(&json, NULL, "alaw");
        xiaotai_json_array_end(&json);
    }
    if (media->receive) {
        xiaotai_json_put_int(&json, "down_audio_streamid", media->receive_stream);
        xiaotai_json_array_begin(&json, "down_audio_mt");
        for (size_t i = 0; i < XIAOTAI_LINK_RECEIVE_FORMATS; ++i) {
            const xiaotai_link_codec_t codec = media->receive_formats[i].codec;
            if (codec == XIAOTAI_LINK_CODEC_G711A) xiaotai_json_put_string(&json, NULL, "alaw");
            if (codec == XIAOTAI_LINK_CODEC_OPUS) xiaotai_json_put_string(&json, NULL, "opus");
        }
        xiaotai_json_array_end(&json);
    }
    if (media->send || media->receive) {
        xiaotai_json_put_int(&json, "audio_rate", media->send ? media->send_format.rate_hz :
                                                        media->receive_formats[0].rate_hz);
        xiaotai_json_put_int(&json, "audio_channels", 1);
    }
    xiaotai_json_object_end(&json);
    size_t length;
    if (xiaotai_json_writer_end(&json, &length) != XIAOTAI_OK || length > capacity) return overflow();
    memcpy(out, audio, --length);
    if (stream_has_video()) {
        char suffix[80];
        const int m = snprintf(suffix, sizeof(suffix),
                               ",\"up_video_streamid\":%u,\"down_video_streamid\":%u",
                               (unsigned)config->up_video_stream, (unsigned)config->down_video_stream);
        if (m < 0 || (size_t)m >= sizeof(suffix)) return overflow();
        if ((size_t)m + 1U <= capacity - length &&
            xiaotai_platform_scene_parts(XIAOTAI_STREAM_ACTIVITY, XIAOTAI_STREAM_PROFILE_SCENE,
                                        out, capacity - (size_t)m - 1U, &length)) {
            memcpy(out + length, suffix, (size_t)m);
            length += (size_t)m;
        } else {
            stream_profile_overflow();
        }
    }
    append_controls(out, capacity, &length);
    out[length++] = '}';
    return (int)length;
}

xiaotai_err_t stream_profile_register(void)
{
    return xiaotai_platform_profile_scene(XIAOTAI_STREAM_PROFILE_SCENE, write_profile, NULL);
}
