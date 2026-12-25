// SPDX-License-Identifier: MIT
#include "companion_internal.h"
#include "robot_hold.h"

#include <stdio.h>
#include <string.h>

#include "xiaotai/json.h"
#include "xiaotai/modules/stream.h"
#include "xiaotai/port/os.h"

#define UI_STOP "companion.stream.stop"

static uint32_t shown_generation;
static int64_t shown_since_us;

/* Viewer hardware controls. The official player sends 0x18004 JSON on the
 * current stream link and renews a hold every 250 ms. The board also has its
 * own watchdog; stopping here at 550 ms leaves margin before the 600 ms limit. */
#define ROBOT_CONTROL_TTL_MS 550U
#define ROBOT_CONTROL_SLOTS 12U
#define ROBOT_CONTROL_NONE 255U
enum {
    ROBOT_CONTROL_CENTER = 4,
    ROBOT_CONTROL_K1 = 5,
    ROBOT_CONTROL_K4 = 8,
    ROBOT_CONTROL_K5 = 9,
    ROBOT_CONTROL_K6 = 10,
    ROBOT_CONTROL_K7 = 11,
};
#define ROBOT_SERVO_MIN 0
#define ROBOT_SERVO_MAX 70
#define ROBOT_SERVO_CENTER 35
#define ROBOT_SERVO_STEP 5

typedef struct {
    uint32_t generation, timer;
    int64_t deadline_us;
    int64_t last_seq[ROBOT_CONTROL_SLOTS];
    uint8_t active;
    char field[33], value[65], req_id[64];
} robot_controls_state_t;

static robot_controls_state_t robot_controls = {.active = ROBOT_CONTROL_NONE};
static const char *const robot_control_names[ROBOT_CONTROL_SLOTS] = {
    "dpad_up", "dpad_down", "dpad_left", "dpad_right", "center",
    "k1", "k2", "k3", "k4", "k5", "k6", "k7",
};
static const char *const robot_control_values[] = {"up", "down", "left", "right"};
static const char *const robot_control_servo_values[] = {"left", "right", "center"};
static const char *const robot_control_motion[] = {"正在前进", "正在后退", "正在左转", "正在右转"};
static const char robot_controls_profile_json[] =
    "\"controls\":{\"default_collapsed\":false,"
    "\"dpad\":{\"field\":\"dpad\",\"mode\":\"hold\"},"
    "\"center\":{\"label\":\"停车\",\"field\":\"center\",\"value\":\"reset\",\"mode\":\"click\"},"
    "\"keys\":["
    "{\"slot\":\"k1\",\"visible\":false},"
    "{\"slot\":\"k2\",\"visible\":false},"
    "{\"slot\":\"k3\",\"visible\":false},"
    "{\"slot\":\"k4\",\"label\":\"舵机左\",\"field\":\"servo\",\"value\":\"left\",\"mode\":\"click\"},"
    "{\"slot\":\"k5\",\"label\":\"舵机右\",\"field\":\"servo\",\"value\":\"right\",\"mode\":\"click\"},"
    "{\"slot\":\"k6\",\"label\":\"回中\",\"field\":\"servo\",\"value\":\"center\",\"mode\":\"click\"},"
    "{\"slot\":\"k7\",\"visible\":false}"
    "]}";

static int robot_control_index(const char *name)
{
    for (unsigned i = 0; i < ROBOT_CONTROL_SLOTS; ++i)
        if (!strcmp(name, robot_control_names[i])) return (int)i;
    return -1;
}

static bool robot_control_valid_id(const char *id)
{
    for (; *id; ++id)
        if ((unsigned char)*id < 0x21 || (unsigned char)*id > 0x7e) return false;
    return true;
}

static void robot_control_receipt(uint32_t generation, const char *req_id, const char *control,
                                  int ok, bool active, const char *message)
{
    char payload[256];
    xiaotai_json_writer_t json;
    xiaotai_json_writer_init(&json, payload, sizeof(payload));
    xiaotai_json_object_begin(&json, NULL);
    xiaotai_json_put_string(&json, "req_id", req_id);
    xiaotai_json_put_string(&json, "control", control);
    if (ok >= 0) {
        xiaotai_json_put_bool(&json, "ok", ok != 0);
        xiaotai_json_put_int(&json, "code", ok ? 0 : 400);
    }
    xiaotai_json_put_bool(&json, "active", active);
    if (message && *message) xiaotai_json_put_string(&json, "message", message);
    xiaotai_json_object_end(&json);
    size_t length = 0;
    if (xiaotai_json_writer_end(&json, &length) == XIAOTAI_OK)
        (void)xiaotai_link_command(generation, XIAOTAI_STREAM_CONTROL_RECEIPT, payload, length);
}

static void robot_controls_reset(bool stop_robot)
{
    if (robot_controls.timer) {
        xiaotai_timer_cancel(robot_controls.timer);
        robot_controls.timer = 0;
    }
    if (stop_robot && robot_controls.active != ROBOT_CONTROL_NONE && ws_robot_hold_stop) ws_robot_hold_stop();
    memset(&robot_controls, 0, sizeof(robot_controls));
    robot_controls.active = ROBOT_CONTROL_NONE;
}

static void robot_controls_ended(void *ctx, uint32_t generation)
{
    (void)ctx;
    (void)generation;
    robot_controls_reset(true);
}

static void robot_controls_timeout(void *ctx)
{
    (void)ctx;
    robot_controls.timer = 0;
    if (robot_controls.active == ROBOT_CONTROL_NONE) return;
    const uint32_t generation = robot_controls.generation;
    const unsigned slot = robot_controls.active;
    const int64_t now = xiaotai_time_us();
    if (now < robot_controls.deadline_us) {
        uint32_t remaining = (uint32_t)((robot_controls.deadline_us - now + 999) / 1000);
        if (remaining > ROBOT_CONTROL_TTL_MS) remaining = ROBOT_CONTROL_TTL_MS;
        if (xiaotai_timer_start(remaining, robot_controls_timeout, NULL, &robot_controls.timer) == XIAOTAI_OK)
            return;
        robot_controls.active = ROBOT_CONTROL_NONE;
        robot_controls.deadline_us = 0;
        if (ws_robot_hold_stop) ws_robot_hold_stop();
        robot_control_receipt(generation, robot_controls.req_id, robot_control_names[slot], 0, false,
                              "无法续期，已停车");
    } else {
        robot_controls.active = ROBOT_CONTROL_NONE;
        robot_controls.deadline_us = 0;
        if (ws_robot_hold_stop) ws_robot_hold_stop();
        robot_control_receipt(generation, robot_controls.req_id, robot_control_names[slot], 0, false,
                              "超时未收到续期，已停车");
    }
    robot_controls.field[0] = robot_controls.value[0] = robot_controls.req_id[0] = '\0';
}

static int robot_controls_profile(char *out, size_t capacity, void *ctx)
{
    (void)ctx;
    const size_t length = sizeof(robot_controls_profile_json) - 1U;
    if (length > capacity) return -1;
    memcpy(out, robot_controls_profile_json, length);
    return (int)length;
}

static bool robot_control_field(const xiaotai_json_doc_t *doc, const char *name, char *out, size_t capacity)
{
    return xiaotai_json_string(doc, xiaotai_json_get(doc, 0, name), out, capacity, NULL) == XIAOTAI_OK;
}

static void robot_controls_servo(uint32_t generation, const char *req_id, const char *control, int slot)
{
    if (robot_controls.active != ROBOT_CONTROL_NONE) {
        robot_control_receipt(generation, req_id, control, 0, false, "请先松开方向键");
        return;
    }
    if (!ws_robot_servo_get || !ws_robot_servo_set) {
        robot_control_receipt(generation, req_id, control, 0, false, "舵机控制不可用");
        return;
    }
    int current = ws_robot_servo_get();
    if (current < ROBOT_SERVO_MIN) current = ROBOT_SERVO_MIN;
    if (current > ROBOT_SERVO_MAX) current = ROBOT_SERVO_MAX;
    int target = current;
    if (slot == ROBOT_CONTROL_K4) target = current - ROBOT_SERVO_STEP;
    else if (slot == ROBOT_CONTROL_K5) target = current + ROBOT_SERVO_STEP;
    else target = ROBOT_SERVO_CENTER;
    if (target < ROBOT_SERVO_MIN) target = ROBOT_SERVO_MIN;
    if (target > ROBOT_SERVO_MAX) target = ROBOT_SERVO_MAX;
    if (slot == ROBOT_CONTROL_K4 && target == current) {
        robot_control_receipt(generation, req_id, control, 1, false, "已到最左限位");
        return;
    }
    if (slot == ROBOT_CONTROL_K5 && target == current) {
        robot_control_receipt(generation, req_id, control, 1, false, "已到最右限位");
        return;
    }
    if (!ws_robot_servo_set(target)) {
        robot_control_receipt(generation, req_id, control, 0, false, "舵机正忙，请稍后再试");
        return;
    }
    char message[40];
    if (slot == ROBOT_CONTROL_K6) snprintf(message, sizeof(message), "舵机已回中 %d°", target);
    else snprintf(message, sizeof(message), "舵机 %d°", target);
    robot_control_receipt(generation, req_id, control, 1, false, message);
}

static void robot_controls_command(void *ctx, uint32_t generation, const xiaotai_link_command_t *command)
{
    (void)ctx;
    if (!command || command->dropped || !command->data || !command->size ||
        command->word != XIAOTAI_STREAM_CONTROL_COMMAND) return;

    xiaotai_json_token_t tokens[24];
    xiaotai_json_doc_t doc;
    size_t count = 0;
    if (xiaotai_json_parse((const char *)command->data, command->size, tokens, 24, &count, &doc) != XIAOTAI_OK)
        return;
    char req_id[64] = {0}, control[12] = {0};
    if (!robot_control_field(&doc, "req_id", req_id, sizeof(req_id)) || !*req_id ||
        !robot_control_valid_id(req_id)) return;
    if (!robot_control_field(&doc, "control", control, sizeof(control))) {
        robot_control_receipt(generation, req_id, "unknown", 0, false, "无效的控制");
        return;
    }
    if (robot_controls.generation != generation) {
        robot_controls_reset(true);
        robot_controls.generation = generation;
    }
    const int slot = robot_control_index(control);
    if (slot < 0) {
        robot_control_receipt(generation, req_id, control, 0, false, "不支持的按键");
        return;
    }
    char action_name[16] = {0}, field[33] = {0}, value[65] = {0};
    int64_t seq = 0, ts = 0;
    if (!robot_control_field(&doc, "action", action_name, sizeof(action_name)) ||
        !robot_control_field(&doc, "field", field, sizeof(field)) || !*field ||
        !robot_control_field(&doc, "value", value, sizeof(value)) || !*value ||
        xiaotai_json_int(&doc, xiaotai_json_get(&doc, 0, "seq"), &seq) != XIAOTAI_OK || seq <= 0 ||
        xiaotai_json_int(&doc, xiaotai_json_get(&doc, 0, "ts"), &ts) != XIAOTAI_OK || ts <= 0) {
        robot_control_receipt(generation, req_id, control, 0, false, "按键指令格式错误");
        return;
    }
    enum { ACTION_CLICK, ACTION_START, ACTION_PING, ACTION_STOP } action;
    if (!strcmp(action_name, "click")) action = ACTION_CLICK;
    else if (!strcmp(action_name, "hold_start")) action = ACTION_START;
    else if (!strcmp(action_name, "hold_ping")) action = ACTION_PING;
    else if (!strcmp(action_name, "hold_stop")) action = ACTION_STOP;
    else {
        robot_control_receipt(generation, req_id, control, 0, false, "按键动作不受支持");
        return;
    }
    if (seq <= robot_controls.last_seq[slot]) {
        robot_control_receipt(generation, req_id, control, 0, robot_controls.active == slot, "指令已过期");
        return;
    }
    robot_controls.last_seq[slot] = seq;

    if (slot == ROBOT_CONTROL_CENTER) {
        if (action != ACTION_CLICK) {
            robot_control_receipt(generation, req_id, control, 0, false, "此按键只支持点击操作");
            return;
        }
        if (robot_controls.timer) {
            xiaotai_timer_cancel(robot_controls.timer);
            robot_controls.timer = 0;
        }
        const bool moving = robot_controls.active != ROBOT_CONTROL_NONE;
        robot_controls.active = ROBOT_CONTROL_NONE;
        robot_controls.deadline_us = 0;
        robot_controls.field[0] = robot_controls.value[0] = robot_controls.req_id[0] = '\0';
        if (moving && ws_robot_hold_stop) ws_robot_hold_stop();
        robot_control_receipt(generation, req_id, control, -1, false, NULL);
        return;
    }
    if (slot >= ROBOT_CONTROL_K4 && slot <= ROBOT_CONTROL_K6) {
        if (action != ACTION_CLICK) {
            robot_control_receipt(generation, req_id, control, 0, false, "此按键只支持点击操作");
            return;
        }
        if (strcmp(field, "servo") || strcmp(value, robot_control_servo_values[slot - ROBOT_CONTROL_K4])) {
            robot_control_receipt(generation, req_id, control, 0, false, "按键映射不受支持");
            return;
        }
        robot_controls_servo(generation, req_id, control, slot);
        return;
    }
    if (slot >= ROBOT_CONTROL_K1) {
        robot_control_receipt(generation, req_id, control, 0, false, "此按键尚未映射");
        return;
    }
    if (action == ACTION_CLICK) {
        robot_control_receipt(generation, req_id, control, 0, false, "此按键只支持按住操作");
        return;
    }
    if (strcmp(field, "dpad") ||
        strcmp(value, action == ACTION_STOP ? "stop" : robot_control_values[slot])) {
        robot_control_receipt(generation, req_id, control, 0, false, "按键映射不受支持");
        return;
    }

    const int64_t now = xiaotai_time_us();
    if (action == ACTION_START) {
        if (robot_controls.active != ROBOT_CONTROL_NONE) {
            if (robot_controls.active == slot && !strcmp(robot_controls.field, field) &&
                !strcmp(robot_controls.value, value))
                robot_control_receipt(generation, req_id, control, -1, true, NULL);
            else
                robot_control_receipt(generation, req_id, control, 0, false, "另一个方向正在执行");
            return;
        }
        if (!ws_robot_hold_start || !ws_robot_hold_refresh ||
            !ws_robot_hold_start(slot, ROBOT_CONTROL_TTL_MS)) {
            robot_control_receipt(generation, req_id, control, 0, false, "无法启动，请检查底盘或稍后再试");
            return;
        }
        robot_controls.active = (uint8_t)slot;
        robot_controls.deadline_us = now + (int64_t)ROBOT_CONTROL_TTL_MS * 1000;
        strcpy(robot_controls.field, field);
        strcpy(robot_controls.value, value);
        strcpy(robot_controls.req_id, req_id);
        if (xiaotai_timer_start(ROBOT_CONTROL_TTL_MS, robot_controls_timeout, NULL, &robot_controls.timer) !=
            XIAOTAI_OK) {
            robot_controls.active = ROBOT_CONTROL_NONE;
            robot_controls.deadline_us = 0;
            if (ws_robot_hold_stop) ws_robot_hold_stop();
            robot_controls.field[0] = robot_controls.value[0] = robot_controls.req_id[0] = '\0';
            robot_control_receipt(generation, req_id, control, 0, false, "定时保护不可用，未启动");
            return;
        }
        robot_control_receipt(generation, req_id, control, 1, true, robot_control_motion[slot]);
        return;
    }
    if (action == ACTION_PING) {
        if (robot_controls.active != slot || strcmp(robot_controls.field, field) ||
            strcmp(robot_controls.value, value)) {
            robot_control_receipt(generation, req_id, control, 0, false,
                                  robot_controls.active == ROBOT_CONTROL_NONE ? "已停止，请重新按下" :
                                                                                         "另一个方向正在执行");
            return;
        }
        if (now >= robot_controls.deadline_us || !ws_robot_hold_refresh ||
            !ws_robot_hold_refresh(ROBOT_CONTROL_TTL_MS)) {
            if (robot_controls.timer) {
                xiaotai_timer_cancel(robot_controls.timer);
                robot_controls.timer = 0;
            }
            robot_controls.active = ROBOT_CONTROL_NONE;
            robot_controls.deadline_us = 0;
            if (ws_robot_hold_stop) ws_robot_hold_stop();
            robot_controls.field[0] = robot_controls.value[0] = robot_controls.req_id[0] = '\0';
            robot_control_receipt(generation, req_id, control, 0, false, "移动已停止，请重新按下");
            return;
        }
        robot_controls.deadline_us = now + (int64_t)ROBOT_CONTROL_TTL_MS * 1000;
        strcpy(robot_controls.req_id, req_id);
        return; /* Successful pings are silent; only state changes need receipts. */
    }
    if (robot_controls.active == slot) {
        if (robot_controls.timer) {
            xiaotai_timer_cancel(robot_controls.timer);
            robot_controls.timer = 0;
        }
        robot_controls.active = ROBOT_CONTROL_NONE;
        robot_controls.deadline_us = 0;
        if (ws_robot_hold_stop) ws_robot_hold_stop();
        robot_controls.field[0] = robot_controls.value[0] = robot_controls.req_id[0] = '\0';
    }
    robot_control_receipt(generation, req_id, control, -1, false, NULL);
}

static const xiaotai_stream_control_hooks_t robot_control_hooks = {
    .profile = robot_controls_profile, .command = robot_controls_command, .ended = robot_controls_ended,
};

static uint32_t active_stream(xiaotai_stream_status_t *stream)
{
    xiaotai_stream_status(stream);
    return stream->phase == XIAOTAI_STREAM_ACTIVE ? stream->generation : 0;
}

static bool follows_stream(void)
{
    return companion.has_display && (companion.style->policy & XIAOTAI_APP_COMPANION_FOLLOW_SESSIONS);
}

static bool on_stream_view(void)
{
    return companion_on_page(XIAOTAI_APP_COMPANION_PAGE_HOME) ||
           companion_on_page(XIAOTAI_APP_COMPANION_PAGE_STREAM);
}

static bool pending(uint32_t generation)
{
    return companion_session_pending(XIAOTAI_INTENT_STREAM_STOP, generation);
}

static const char *stream_text(const xiaotai_stream_status_t *stream)
{
    if (pending(stream->generation)) return "正在结束";
    return stream->video_declared ? "远程查看中" : "远程对讲中";
}

static xiaotai_view_action_t stop_action(const xiaotai_stream_status_t *stream, bool back)
{
    return (xiaotai_view_action_t){
        .role = back ? XIAOTAI_ROLE_BACK : XIAOTAI_ROLE_AUX,
        .icon = back ? XIAOTAI_ICON_BACK : XIAOTAI_ICON_STOP,
        .label = back ? NULL : stream->video_declared ? "结束查看" : "结束对讲",
        .intent = UI_STOP, .value = (int32_t)stream->generation,
        .state = pending(stream->generation) ? XIAOTAI_STATE_BUSY :
                 back ? 0 : XIAOTAI_STATE_TAP_LOCAL_REJECTION,
    };
}

static bool page_arg(int32_t arg)
{
    xiaotai_stream_status_t stream;
    return arg == 0 && shown_generation && shown_generation == active_stream(&stream);
}

static void build_stream(xiaotai_view_t *view, int32_t unused)
{
    (void)unused;
    view->kind = XIAOTAI_VIEW_NOTICE;
    xiaotai_stream_status_t stream;
    if (!shown_generation || active_stream(&stream) != shown_generation) return;
    const bool ending = pending(stream.generation);
    view->text = !ending && companion.config.stream_active_text ?
        companion.config.stream_active_text : stream_text(&stream);
    if (!ending && companion.config.stream_show_elapsed) {
        const int64_t now = xiaotai_time_us();
        const int64_t seconds = now > shown_since_us ? (now - shown_since_us) / INT64_C(1000000) : 0;
        view->timer_s = seconds > INT32_MAX ? INT32_MAX : (int32_t)seconds;
        view->timer_mode = XIAOTAI_TIMER_ELAPSED;
    }
    companion.buffer->actions[0] = stop_action(&stream, true);
    view->actions = companion.buffer->actions;
    view->action_count = 1;
}

static bool home_session(companion_home_session_t *session)
{
    xiaotai_stream_status_t stream;
    if (!shown_generation || active_stream(&stream) != shown_generation) return false;
    *session = (companion_home_session_t){.mode = stream.video_declared ?
        COMPANION_HOME_STREAM_VIEW : COMPANION_HOME_STREAM_AUDIO};
    return true;
}

static void decorate(xiaotai_view_t *view)
{
    if (view->kind != XIAOTAI_VIEW_HOME || strcmp(view->id, XIAOTAI_APP_COMPANION_PAGE_HOME)) return;
    xiaotai_stream_status_t stream;
    if (!shown_generation || active_stream(&stream) != shown_generation) return;
    view->flags &= ~(uint32_t)XIAOTAI_VIEW_MAY_SLEEP;
    view->text = NULL;
    if (pending(stream.generation) && !(companion.style->policy & XIAOTAI_APP_COMPANION_HOME_NETWORK_STATUS) &&
        !xiaotai_quiesced() && !companion_save_failure_home()) view->status = stream_text(&stream);
    if (view->actions == companion.buffer->actions && view->action_count < XIAOTAI_VIEW_ACTIONS_MAX)
        companion.buffer->actions[view->action_count++] = stop_action(&stream, false);
}

static xiaotai_err_t perform(uint32_t generation)
{
    xiaotai_stream_status_t stream;
    if (!generation || active_stream(&stream) != generation) return XIAOTAI_ERR_INVALID_STATE;
    if (pending(generation)) return XIAOTAI_OK;
    const xiaotai_err_t err = xiaotai_stream_stop(generation);
    if (err == XIAOTAI_OK) {
        companion_session_accepted(XIAOTAI_INTENT_STREAM_STOP, generation);
        if (on_stream_view()) companion_render();
    }
    return err;
}

static xiaotai_err_t session(const xiaotai_args_t *args)
{
    if (strcmp(args->text, XIAOTAI_INTENT_STREAM_STOP)) return XIAOTAI_ERR_NOT_SUPPORTED;
    return perform((uint32_t)args->value);
}

static xiaotai_err_t end(uint32_t generation)
{
    xiaotai_stream_status_t stream;
    const uint32_t active = active_stream(&stream);
    if (!active || (generation && active != generation)) return XIAOTAI_ERR_NOT_SUPPORTED;
    return perform(active);
}

static void ui_stop(const xiaotai_args_t *args, void *unused)
{
    (void)unused;
    if (!on_stream_view()) {
        ++companion.status.stale;
        return;
    }
    xiaotai_args_t request = {.value = args->value, .text = XIAOTAI_INTENT_STREAM_STOP};
    companion_session_dispatch(&request);
}

static void present(uint32_t generation)
{
    const bool changed = shown_generation != generation;
    shown_generation = generation;
    if (changed) shown_since_us = xiaotai_time_us();
    companion_session_context(XIAOTAI_APP_COMPANION_CONTEXT_SESSION, generation);
    if (!companion.status.foreground || companion.status.setup) return;
    if (changed) {
        companion_feedback_session(COMPANION_FEEDBACK_ACTIVE, generation);
        companion_home_interaction();
        companion_user_activity();
    }
    if (follows_stream() && !companion_on_page(XIAOTAI_APP_COMPANION_PAGE_STREAM)) {
        const xiaotai_err_t err = companion_show_page(XIAOTAI_APP_COMPANION_PAGE_STREAM, 0);
        if (err != XIAOTAI_OK) companion_refuse(XIAOTAI_APP_COMPANION_PAGE_STREAM, err);
    } else if (on_stream_view()) companion_render();
}

static void leave(bool failed)
{
    const uint32_t previous = shown_generation;
    shown_generation = 0;
    /* A preempting session's owner may already have set its context. */
    if (!xiaotai_activity_current(NULL)) companion_session_context(NULL, 0);
    companion_feedback_session(failed ? COMPANION_FEEDBACK_FAILED : COMPANION_FEEDBACK_IDLE, previous);
    if (companion_on_page(XIAOTAI_APP_COMPANION_PAGE_STREAM)) (void)companion_reset_home(0);
    else (void)companion_remove_page(XIAOTAI_APP_COMPANION_PAGE_STREAM);
    companion_home_interaction();
    companion_user_activity();
}

static const xiaotai_stream_ended_t *ended_event(const xiaotai_event_t *event)
{
    const xiaotai_stream_ended_t *ended = event->data;
    return ended && event->size == sizeof(*ended) && ended->started &&
        shown_generation && ended->generation == shown_generation ? ended : NULL;
}

static bool claim(const xiaotai_event_t *event)
{
    xiaotai_stream_status_t stream;
    if (!strcmp(event->name, XIAOTAI_EVENT_STREAM_STARTED)) {
        const uint32_t generation = (uint32_t)event->args.value;
        return !companion.status.setup && generation && active_stream(&stream) == generation;
    }
    if (!strcmp(event->name, XIAOTAI_EVENT_STREAM_ENDED))
        return companion.status.foreground && ended_event(event) && !active_stream(&stream);
    return false;  /* Changes in admission alone do not present a session. */
}

static void stream_event(const xiaotai_event_t *event, void *unused)
{
    (void)unused;
    xiaotai_stream_status_t stream;
    const uint32_t active = active_stream(&stream);
    if (!strcmp(event->name, XIAOTAI_EVENT_STREAM_STARTED)) {
        if (active && active == (uint32_t)event->args.value) present(active);
        return;
    }
    const xiaotai_stream_ended_t *ended = ended_event(event);
    if (!ended || active == ended->generation) return;
    if (active) return;  /* The new stream's own start event will present it. */
    const bool visible = on_stream_view();
    const bool failed = ended->error != XIAOTAI_OK || ended->end == XIAOTAI_STREAM_END_MEDIA ||
        ended->end == XIAOTAI_STREAM_END_LINK;
    leave(failed);
    if (visible && failed) {
        const xiaotai_err_t error = ended->error != XIAOTAI_OK ? ended->error : XIAOTAI_FAIL;
        /* Keep the deployed failed-session hold only on products that require it. */
        if (companion.config.hold_refuses_sessions && follows_stream() && !xiaotai_activity_current(NULL) &&
            companion_session_result("呼叫失败", true) == XIAOTAI_OK) {
            companion_report_refusal(XIAOTAI_INTENT_STREAM_STOP, error);
            return;
        }
        companion_refuse(XIAOTAI_INTENT_STREAM_STOP, error);
    }
    if (companion.status.foreground && !companion.status.setup && !xiaotai_activity_current(NULL) &&
        xiaotai_app_entry() == XIAOTAI_APP_ENTRY_PRESENT) (void)xiaotai_app_return();
}

static void foreground(bool visible)
{
    if (!visible) return;
    xiaotai_stream_status_t stream;
    const uint32_t active = active_stream(&stream);
    if (active) present(active);
    else if (shown_generation) leave(false);
}

static xiaotai_err_t init(void)
{
    xiaotai_err_t err = XIAOTAI_EVENT_SUBSCRIBE_CONST(XIAOTAI_EVENT_STREAM_STARTED, stream_event, NULL);
    if (err == XIAOTAI_OK) err = XIAOTAI_EVENT_SUBSCRIBE_CONST(XIAOTAI_EVENT_STREAM_ENDED, stream_event, NULL);
    if (err == XIAOTAI_OK && ws_robot_hold_start && ws_robot_hold_refresh && ws_robot_hold_stop &&
        ws_robot_servo_get && ws_robot_servo_set)
        err = xiaotai_stream_set_control_hooks(&robot_control_hooks);
    if (err == XIAOTAI_OK && companion.has_display)
        err = xiaotai_intent_handle_ex(UI_STOP, ui_stop, NULL, XIAOTAI_INTENT_LOCAL);
    if (err == XIAOTAI_OK && follows_stream()) {
        static const companion_page_t stream_page = {.id = XIAOTAI_APP_COMPANION_PAGE_STREAM, .title = "实时查看",
            .build = build_stream, .arg_valid = page_arg};
        err = companion_page_register(&stream_page);
    }
    return err;
}

static void reset(void)
{
    shown_generation = 0;
    shown_since_us = 0;
}

const xiaotai_app_companion_part_t xiaotai_app_companion_with_stream = {
    .name = "stream", .init = init, .claim = claim, .foreground = foreground, .reset = reset,
    .decorate_view = decorate, .home_session = home_session, .session = session, .end = end,
};
