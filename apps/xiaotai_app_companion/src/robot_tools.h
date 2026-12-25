// SPDX-License-Identifier: MIT
#pragma once
#include <stdio.h>
// Optional board bridge. Only boards providing all three hooks expose tools.
// Slot 0 holds one ordinary request. Slot 1 is reserved for stop.
extern bool ws_robot_submit(const char *,int,int) __attribute__((weak));
extern bool ws_robot_poll(int,char *,size_t) __attribute__((weak));
extern void ws_robot_cancel(void) __attribute__((weak));

typedef struct { uint32_t session,request,timer; } robot_pending_t;
static robot_pending_t robot_pending[2];

static void robot_reject(uint32_t session,uint32_t request,const char *status)
{
    char json[96];
    snprintf(json,sizeof(json),"{\"ok\":false,\"status\":\"%s\"}",status);
    (void)xiaotai_ai_talk_tool_reply(session,request,json);
}
static bool robot_active(uint32_t session)
{
    xiaotai_ai_talk_status_t s;
    xiaotai_ai_talk_status(&s);
    return session && s.session==session && s.phase>=XIAOTAI_AI_TALK_LISTENING &&
           s.phase<XIAOTAI_AI_TALK_ENDING;
}
static void robot_check(void *ctx)
{
    robot_pending_t *p=ctx;
    int slot=(int)(p-robot_pending);
    char json[192];
    p->timer=0;
    if (!robot_active(p->session)) {
        if (!slot) ws_robot_cancel();
        p->session=0;
        return;
    }
    if (ws_robot_poll(slot,json,sizeof(json))) {
        (void)xiaotai_ai_talk_tool_reply(p->session,p->request,json);
    } else if (xiaotai_timer_start(20,robot_check,p,&p->timer)==XIAOTAI_OK) {
        return;
    } else {
        if (!slot) ws_robot_cancel();
        robot_reject(p->session,p->request,"result_unknown");
    }
    p->session=0;
}
static void robot_tool(const xiaotai_ai_talk_tool_call_t *c,void *unused)
{
    (void)unused;
    if (!c->device_action || !robot_active(c->session)) return;
    const bool stop=!strcmp(c->name,"robot_stop");
    robot_pending_t *p=&robot_pending[stop?1:0];
    int32_t value=0, duration_ms=2500;
    if (!strcmp(c->name,"robot_move")) {
        char word[16];
        const char *dirs[]={"forward","backward","left","right"};
        if (xiaotai_ai_talk_tool_arg_word(c,"direction",word,sizeof(word))) goto invalid;
        while (value<4 && strcmp(word,dirs[value])) ++value;
        if (value==4) goto invalid;
        const int e=xiaotai_ai_talk_tool_arg_int(c,"duration_ms",&duration_ms);
        if (e==XIAOTAI_ERR_NOT_FOUND) duration_ms=2500;
        else if (e || duration_ms<100 || duration_ms>3000) goto invalid;
    } else if (!strcmp(c->name,"robot_head")) {
        if (xiaotai_ai_talk_tool_arg_int(c,"angle",&value) || value<0 || value>70) goto invalid;
    } else if (!stop && strcmp(c->name,"robot_distance")) goto invalid;
    if (p->session || (!stop && robot_pending[1].session)) {
        robot_reject(c->session,c->request,"busy");
        return;
    }
    *p=(robot_pending_t){.session=c->session,.request=c->request};
    if (xiaotai_timer_start(20,robot_check,p,&p->timer)!=XIAOTAI_OK) {
        if (stop) ws_robot_cancel();
        p->session=0;
        robot_reject(c->session,c->request,"unavailable");
    } else if (!ws_robot_submit(c->name,value,duration_ms)) {
        xiaotai_timer_cancel(p->timer);
        *p=(robot_pending_t){0};
        robot_reject(c->session,c->request,"busy");
    }
    return;
invalid:
    robot_reject(c->session,c->request,"invalid_params");
}
static void robot_reset(void)
{
    if (robot_pending[0].session) ws_robot_cancel();
    for (unsigned i=0;i<2;++i) {
        xiaotai_timer_cancel(robot_pending[i].timer);
        robot_pending[i]=(robot_pending_t){0};
    }
}
static xiaotai_err_t robot_init(void)
{
    if (!ws_robot_submit || !ws_robot_poll || !ws_robot_cancel) return XIAOTAI_OK;
    static const char *const names[]={"robot_move","robot_head","robot_stop","robot_distance"};
    for (unsigned i=0;i<4;++i) {
        xiaotai_err_t err=xiaotai_ai_talk_tool_register(names[i],robot_tool,NULL);
        if (err) return err;
    }
    return XIAOTAI_OK;
}
